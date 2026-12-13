#include "sim/engine.hpp"
#include "sim/render.hpp"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <new>
#include <sstream>
namespace {bool checking_allocations=false;size_t allocations=0;bool check(bool ok,const char* text){if(!ok)std::fprintf(stderr,"FAIL: %s\n",text);return ok;}}
void* operator new(std::size_t n){if(checking_allocations)++allocations;if(void* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){if(checking_allocations)++allocations;if(void* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void operator delete(void* p)noexcept{std::free(p);}void operator delete[](void* p)noexcept{std::free(p);}
void operator delete(void* p,std::size_t)noexcept{std::free(p);}void operator delete[](void* p,std::size_t)noexcept{std::free(p);}
int main(){
  sim::World a,b;a.initialize(42,8,32,32);b.initialize(42,8,32,32);bool ok=check(a.state_hash()==b.state_hash(),"same seed initializes byte-identical swarm state");
  std::ostringstream invalid;sim::inspect_agent(a,sim::invalid_id,invalid);ok&=check(invalid.str().find("agent id out of range")!=std::string::npos,"out-of-range inspection is clear");
  const sim::Id id=0;const uint32_t here=uint32_t(a.pos_y[id])*a.width+uint32_t(a.pos_x[id]);a.cells[here].energy=500;const int before=a.energy[id];a.dispatch_intent(id,{uint32_t(sim::Action::Harvest),here,0});a.step();
  ok&=check(a.cells[here].energy==0&&a.energy[id]>=before+498,"harvest moves nutrient energy into the agent");
  bool harvest_event=false;for(size_t i=0;i<a.chronicle.size();++i)harvest_event|=a.chronicle.at(i).type==sim::EventType::Harvest;ok&=check(harvest_event,"harvest produces a meaningful event");
  sim::World nutrient;nutrient.initialize(43,1,16,16);uint32_t patch=sim::invalid_id;for(uint32_t i=0;i<nutrient.cells.size();++i)if(nutrient.cells[i].fertility){patch=i;nutrient.cells[i].energy=0;break;}nutrient.step(nutrient.parameters.nutrient_regen_period);
  ok&=check(patch!=sim::invalid_id&&nutrient.cells[patch].energy>0,"rich nutrient zones naturally regenerate energy");
  sim::World clans;clans.initialize(44,3,16,16);for(sim::Id i=0;i<clans.alive.size();++i)if(i>=3)clans.alive[i]=0;clans.pos_x[0]=6;clans.pos_y[0]=6;clans.pos_x[1]=7;clans.pos_y[1]=6;clans.pos_x[2]=5;clans.pos_y[2]=6;clans.clan_id[0]=clans.clan_id[1]=clans.clan_id[2]=7;
  sim::AgentView view{};clans.fill_agent_view(0,view);ok&=check(view.nearby_allies==2&&view.clan_id==7,"local sensors identify same-clan neighbors");
  const int ally_hp=clans.hp[1];clans.dispatch_intent(0,{uint32_t(sim::Action::Attack),1,0});clans.step();ok&=check(clans.hp[1]==ally_hp,"same-clan attacks are rejected");
  clans.energy[0]=2000;clans.energy[1]=100;clans.dispatch_intent(0,{uint32_t(sim::Action::Share),1,150});clans.step();bool shared=false;for(size_t i=0;i<clans.chronicle.size();++i)if(clans.chronicle.at(i).type==sim::EventType::Share&&clans.chronicle.at(i).value==150)shared=true;ok&=check(shared&&clans.energy[1]>=249,"share transfers stored energy to a clanmate");
  sim::World structures;structures.initialize(45,1,24,24);structures.pos_x[0]=10;structures.pos_y[0]=10;structures.energy[0]=3000;const uint32_t battery_cell=10u*structures.width+11u;structures.dispatch_intent(0,{uint32_t(sim::Action::Build),battery_cell,int32_t(sim::BlockType::Battery)});structures.step();
  ok&=check(structures.cells[battery_cell].block==sim::BlockType::Battery&&structures.energy[0]<=2700,"battery construction charges its configured energy cost");
  structures.cells[battery_cell].block_energy=900;structures.energy[0]=500;structures.dispatch_intent(0,{uint32_t(sim::Action::Transfer),battery_cell,-1});structures.step();ok&=check(structures.energy[0]>=699&&structures.cells[battery_cell].block_energy==700,"adjacent agents can withdraw energy from charged batteries");
  structures.energy[0]=2500;structures.dispatch_intent(0,{uint32_t(sim::Action::Transfer),battery_cell,1});structures.step();ok&=check(structures.cells[battery_cell].block_energy==900,"surplus agent energy can be deposited into a battery");
  structures.strength[0]=100;structures.dispatch_intent(0,{uint32_t(sim::Action::Break),battery_cell,0});structures.step();ok&=check(structures.cells[battery_cell].block==sim::BlockType::Empty&&structures.cells[battery_cell].energy>=450,"breaking a charged battery spills stored energy into the local nutrient cell");
  const uint32_t wall_cell=10u*structures.width+9u;structures.dispatch_intent(0,{uint32_t(sim::Action::Build),wall_cell,int32_t(sim::BlockType::Wall)});structures.step();ok&=check(structures.cells[wall_cell].block==sim::BlockType::Empty,"per-agent construction cooldown prevents immediate structure spam");
  sim::World generator;generator.parameters.generator_build_cost=800;generator.initialize(46,1,24,24);generator.pos_x[0]=10;generator.pos_y[0]=10;generator.energy[0]=3000;const uint32_t gen_cell=10u*generator.width+11u;generator.dispatch_intent(0,{uint32_t(sim::Action::Build),gen_cell,int32_t(sim::BlockType::Generator)});generator.step();for(uint16_t i=1;i<generator.parameters.generator_build_cost/generator.parameters.generator_contribution;++i){generator.step(generator.parameters.build_cooldown_ticks);generator.dispatch_intent(0,{uint32_t(sim::Action::Build),gen_cell,int32_t(sim::BlockType::Generator)});generator.step();}
  ok&=check(generator.cells[gen_cell].generator_active&&generator.cells[gen_cell].generator_progress==generator.parameters.generator_build_cost,"multi-contribution generator investment completes deterministically");generator.step(5);ok&=check(generator.cells[gen_cell].block_energy>0,"active generator accumulates useful energy");generator.cells[gen_cell].block_energy=400;generator.energy[0]=400;generator.dispatch_intent(0,{uint32_t(sim::Action::Transfer),gen_cell,-1});generator.step();ok&=check(generator.energy[0]>500&&generator.cells[gen_cell].block_energy<400,"low-energy agents can draw from active generators");
  const auto structure_path=std::filesystem::temp_directory_path()/"simplat-structures.snapshot";sim::World structure_copy;std::string structure_error;ok&=check(generator.save(structure_path,structure_error)&&structure_copy.load(structure_path,structure_error)&&structure_copy.state_hash()==generator.state_hash(),"generator state and construction parameters survive snapshot round-trip");std::filesystem::remove(structure_path);
  sim::World solo,cluster;solo.initialize(55,3,16,16);cluster.initialize(55,3,16,16);for(sim::World* w:{&solo,&cluster}){for(sim::Id i=0;i<w->alive.size();++i)if(i>=3)w->alive[i]=0;w->pos_x[0]=8;w->pos_y[0]=8;w->pos_x[1]=9;w->pos_y[1]=8;w->pos_x[2]=7;w->pos_y[2]=8;}
  solo.clan_id[1]=solo.clan_id[2]=2;cluster.clan_id[1]=cluster.clan_id[2]=cluster.clan_id[0];solo.step();cluster.step();ok&=check(cluster.energy[0]>solo.energy[0],"two adjacent clanmates reduce cooperative metabolism");
  sim::World birth;birth.initialize(7,1,12,12);
  birth.energy[0]=3000;const uint32_t founder_clan=birth.clan_id[0];birth.dispatch_intent(0,{uint32_t(sim::Action::Divide),sim::invalid_id,0});birth.step(80);
  ok&=check(birth.living_count()==2&&birth.clan_id[1]==founder_clan&&birth.energy[1]==birth.parameters.birth_energy_cost,"division creates a clan-inheriting offspring from the parent's paid energy cost");
  const auto path=std::filesystem::temp_directory_path()/"simplat-swarm.snapshot";std::string error;sim::World restored;ok&=check(birth.save(path,error)&&restored.load(path,error),"swarm snapshot saves and reloads");ok&=check(restored.state_hash()==birth.state_hash(),"snapshot round-trip preserves ecology and clan state");
  const auto second=std::filesystem::temp_directory_path()/"simplat-swarm-copy.snapshot";restored.save(second,error);std::ifstream first_in(path,std::ios::binary),second_in(second,std::ios::binary);const std::string first_bytes((std::istreambuf_iterator<char>(first_in)),{}),second_bytes((std::istreambuf_iterator<char>(second_in)),{});ok&=check(first_bytes==second_bytes,"restored state serializes byte-identically");std::filesystem::remove(path);std::filesystem::remove(second);
  sim::World ecology,ecology_copy;ecology.initialize(911,8,32,32);ecology.step(700);const auto ecology_path=std::filesystem::temp_directory_path()/"simplat-ecology-window.snapshot";ok&=check(ecology.save(ecology_path,error)&&ecology_copy.load(ecology_path,error),"rolling ecological accounting window survives snapshot load");ok&=check(ecology_copy.ecology_window_ticks()==512&&ecology_copy.state_hash()==ecology.state_hash(),"512-tick ecological window and deterministic state hash survive snapshot round-trip");std::filesystem::remove(ecology_path);
  std::ostringstream story;sim::render_story(birth,story,5);ok&=check(story.str().find("divided")!=std::string::npos,"story summarizes emergent reproduction");
  sim::World hot;hot.initialize(2,32,32,32);allocations=0;checking_allocations=true;hot.step(100);checking_allocations=false;ok&=check(allocations==0,"simulation tick performs no heap allocations");
  return ok?0:1;
}
