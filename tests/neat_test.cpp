#include "neat_brain.hpp"
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <filesystem>
#include <new>
#include <sstream>

namespace {bool count_allocations=false;size_t allocation_count=0;int failures=0;void check(bool value,const char* text){if(!value){std::fprintf(stderr,"FAIL: %s\n",text);++failures;}}}
void* operator new(std::size_t n){if(count_allocations)++allocation_count;if(void* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){if(count_allocations)++allocation_count;if(void* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void operator delete(void* p)noexcept{std::free(p);}void operator delete[](void* p)noexcept{std::free(p);}
void operator delete(void* p,std::size_t)noexcept{std::free(p);}void operator delete[](void* p,std::size_t)noexcept{std::free(p);}

int main(){
  using namespace sim::neat;
  Rng r1=make_rng(99),r2=make_rng(99);Genome a=make_genome(r1),b=make_genome(r2);
  check(a.valid()&&a.hash()==b.hash(),"initial genomes are valid and deterministic");
  uint32_t node=uint32_t(a.nodes.size()),innovation=5000;
  for(int i=0;i<20;++i)mutate(a,r1,node,innovation);
  check(a.valid(),"weight and topology mutation preserve genome validity");
  Genome child=crossover(a,b,r1);check(child.valid(),"crossover yields a valid child");
  float inputs[input_count]{};inputs[0]=0.5f;float outputs[output_count]{};std::vector<float> scratch(max_genome_nodes+1);
  evaluate(child,inputs,input_count,outputs,scratch);bool finite=true;for(float x:outputs)finite&=std::isfinite(x);check(finite,"network evaluation is finite and bounded");

  sim::World world;world.initialize(123,6,24,24);sim::neat::NeatBrainMod mod;world.add_mod(mod);
  std::ostringstream initial_diagnostics;mod.log_summary(initial_diagnostics);
  check(initial_diagnostics.str().find("alive=6")!=std::string::npos,"NEAT diagnostics report the initialized live population before the first tick");
  world.enable_forensic_capture(361);allocation_count=0;count_allocations=true;world.step(361);mod.on_birth(world,6,0,1);count_allocations=false;
  check(allocation_count==0,"NEAT action selection, inheritance, scheduled evolution, and forensic action capture allocate nothing during ticks");
  size_t captured_actions=0;for(size_t i=0;i<world.chronicle.size();++i)if(world.chronicle.at(i).type==sim::EventType::AgentAction)++captured_actions;
  check(captured_actions>0,"forensic capture records the individual action stream");
  check(mod.generation()>=2&&mod.species_count()>1,"population speciation preserves multiple active lineages");
  std::ostringstream details;mod.inspect_agent(world,0,details);check(details.str().find("brain_action=")!=std::string::npos,"inspection reports selected behavior and genome");
  check(details.str().find("clan=")!=std::string::npos,"inspection reports the agent clan");
  std::ostringstream diagnostics;mod.log_summary(diagnostics);check(diagnostics.str().find("share=")!=std::string::npos&&diagnostics.str().find("divide=")!=std::string::npos,"diagnostics report the streamlined action set");check(diagnostics.str().find("species_roles")!=std::string::npos,"NEAT diagnostics include per-species behavior roles");
  std::ostringstream state;mod.save_state(state);sim::neat::NeatBrainMod restored;sim::World second;second.initialize(123,6,24,24);second.add_mod(restored);
  std::istringstream saved(state.str());check(restored.load_state(saved),"NEAT population snapshot state loads into preallocated storage");
  check(restored.state_hash()==mod.state_hash(),"snapshot restoration preserves NEAT state hash");
  for(auto& cell:world.cells)cell.energy=0;uint32_t store=sim::invalid_id;static constexpr int8_t sx[4]={0,1,0,-1},sy[4]={-1,0,1,0};for(int d=0;d<4;++d){const int x=world.pos_x[0]+sx[d],y=world.pos_y[0]+sy[d];if(world.inside(x,y)){const uint32_t candidate=uint32_t(y)*world.width+uint32_t(x);if(!world.cell_occupied(candidate)){store=candidate;break;}}}if(store!=sim::invalid_id){world.cells[store].block=sim::BlockType::Battery;world.cells[store].block_energy=900;world.energy[0]=400;sim::AgentView view{};world.fill_agent_view(0,view);sim::ActionIntent intent{};mod.on_agent_tick(world,0,view,intent);check(intent.action==uint32_t(sim::Action::Transfer)&&intent.target==store&&intent.argument<0,"low-energy NEAT reflex withdraws from an adjacent charged battery");}else check(false,"test setup found a free battery neighbor");
  // Force the deterministic neutrino stream onto a known rare tick (81).
  // Use distinct world/weight seeds to exercise both inputs to the keyed stream.
  sim::World cosmic_a,cosmic_b;cosmic_a.weight_seed=36;cosmic_b.weight_seed=36;
  cosmic_a.initialize(1,1,16,16);cosmic_b.initialize(1,1,16,16);
  sim::neat::NeatBrainMod brain_a,brain_b;cosmic_a.add_mod(brain_a);cosmic_b.add_mod(brain_b);
  allocation_count=0;count_allocations=true;cosmic_a.step(82);count_allocations=false;cosmic_b.step(82);
  size_t neutrinos=0;for(size_t i=0;i<cosmic_a.chronicle.size();++i)if(cosmic_a.chronicle.at(i).type==sim::EventType::CosmicNeutrino)++neutrinos;
  check(neutrinos>0,"rare cosmic neutrino perturbation occurs on the deterministic test stream");
  check(allocation_count==0,"rare cosmic neutrino perturbation performs no heap allocations inside tick");
  check(cosmic_a.state_hash()==cosmic_b.state_hash(),"cosmic neutrino perturbations preserve same-seed deterministic state hashes");
  const auto cosmic_snapshot=std::filesystem::temp_directory_path()/"simplat-cosmic-test.snapshot";
  std::string cosmic_error;check(cosmic_a.save(cosmic_snapshot,cosmic_error),"snapshot saves after cosmic neutrino perturbation");
  sim::World cosmic_restored;cosmic_restored.initialize(1,1,16,16);sim::neat::NeatBrainMod brain_restored;cosmic_restored.add_mod(brain_restored);
  check(cosmic_restored.load(cosmic_snapshot,cosmic_error),"snapshot loader accepts the cosmic neutrino chronicle event");
  check(cosmic_restored.state_hash()==cosmic_a.state_hash(),"cosmic event and NEAT genome restore without changing the state hash");
  std::error_code remove_error;std::filesystem::remove(cosmic_snapshot,remove_error);

  // A 2,400-tick ecology run guards against generator/battery carpet growth.
  sim::World long_run;long_run.initialize(91,24,64,64);sim::neat::NeatBrainMod long_brain;long_run.add_mod(long_brain);long_run.step(2400);
  check(long_run.battery_structure_count()<=long_run.battery_structure_limit(),"long-run battery count stays under its map-scaled cap");
  check(long_run.generator_structure_count()<=long_run.generator_structure_limit(),"long-run generator count stays under its map-scaled cap");
  check(long_run.battery_structure_count()==long_run.battery_structure_limit()&&long_run.generator_structure_count()>=1&&long_run.generator_structure_count()<=long_run.generator_structure_limit(),"2,400-tick test population builds map-limited separated battery and generator landmarks");
  return failures?1:0;
}
