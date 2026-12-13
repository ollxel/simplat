#include "recurrent_brain.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <new>
#include <sstream>
#include <string>

namespace {
bool count_allocations=false;
size_t allocation_count=0;
int failures=0;
void check(bool value,const char* message){if(!value){std::fprintf(stderr,"FAIL: %s\n",message);++failures;}}
struct Outcome {uint32_t alive{};uint64_t energy{};uint64_t birth_energy{};};
Outcome run_ablation(uint64_t seed,sim::brain::BrainMode mode){
  sim::World world;
  // A controlled, deterministic high-throughput test ecology: resources are
  // still finite and local; this fixture lets offspring differences compound
  // instead of making every controller hit the same global famine immediately.
  world.parameters.nutrient_regen_period=8;
  world.parameters.base_metabolism_period=8;
  world.parameters.division_energy_threshold=2400;
  world.initialize(seed,48,96,96);
  sim::brain::RecurrentBrainMod brain(mode);
  world.add_mod(brain);
  world.step(4000);
  Outcome result;result.alive=uint32_t(world.living_count());
  for(size_t id=0;id<world.alive.size();++id)if(world.alive[id])result.energy+=uint64_t(std::max(0,world.energy[id]));
  result.birth_energy=world.energy_ledger().birth_energy_issued;
  return result;
}
}

void* operator new(std::size_t n){if(count_allocations)++allocation_count;if(void* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void* operator new[](std::size_t n){if(count_allocations)++allocation_count;if(void* p=std::malloc(n?n:1))return p;throw std::bad_alloc();}
void operator delete(void* p)noexcept{std::free(p);}
void operator delete[](void* p)noexcept{std::free(p);}
void operator delete(void* p,std::size_t)noexcept{std::free(p);}
void operator delete[](void* p,std::size_t)noexcept{std::free(p);}

int main(){
  using namespace sim::brain;
  sim::World world;world.initialize(123,12,32,32);
  RecurrentBrainMod brain;world.add_mod(brain);
  check(brain.brain(0).active_connections()>0,"founder receives a non-empty fixed-topology recurrent controller");
  int32_t compute_energy=0;for(int tick=0;tick<1000;++tick)compute_energy+=brain.metabolic_cost(world,0);
  check(compute_energy>0,"active neural connections accrue a fractional energy-compute cost over successive ticks");
  const uint64_t founder_hash=brain.brain(0).hash();
  brain.on_birth(world,12,0,0);
  check(brain.brain(12).hash()!=founder_hash,"reproduction creates a heritable child with Gaussian weight mutations");
  check(brain.brain(0).hash()==founder_hash,"mutating a child does not mutate the founder brain");

  allocation_count=0;count_allocations=true;world.step(361);count_allocations=false;
  check(allocation_count==0,"recurrent decision, state update, action resolution, reproduction callbacks and compute billing allocate nothing in tick");
  check(world.energy_ledger().neural_compute_spent>0,"the world ledger records recurrent compute energy separately");
  check(world.energy_ledger().failed_action_spent>0,"invalid controller actions consume and ledger real energy");
  bool recurrent_state_changed=false;
  for(uint32_t id=0;id<world.agent_capacity();++id)for(float state:brain.brain(id).state)recurrent_state_changed|=state!=0.f;
  check(recurrent_state_changed,"recurrent hidden state carries information across ticks");

  std::ostringstream saved_state;brain.save_state(saved_state);
  sim::World restored_world;restored_world.initialize(123,12,32,32);
  RecurrentBrainMod restored;restored_world.add_mod(restored);
  std::istringstream input(saved_state.str());
  check(restored.load_state(input),"RNN4 recurrent state snapshot loads");
  check(restored.state_hash()==brain.state_hash(),"RNN4 snapshot preserves weights, recurrent state, and controller history");

  sim::World duplicate_a,duplicate_b;duplicate_a.initialize(124,12,32,32);duplicate_b.initialize(124,12,32,32);
  RecurrentBrainMod brain_a,brain_b;duplicate_a.add_mod(brain_a);duplicate_b.add_mod(brain_b);
  duplicate_a.step(700);duplicate_b.step(700);
  check(duplicate_a.state_hash()==duplicate_b.state_hash()&&brain_a.state_hash()==brain_b.state_hash(),"recurrent evolution and state remain deterministic for identical seeds");

  sim::World random_world;random_world.initialize(125,12,32,32);
  RecurrentBrainMod random_brain(BrainMode::RandomWeights);random_world.add_mod(random_brain);
  const uint64_t random_parent_hash=random_brain.brain(0).hash();
  random_brain.on_birth(random_world,12,0,0);
  const uint64_t random_child_a=random_brain.brain(12).hash();
  random_brain.on_birth(random_world,13,1,1);
  const uint64_t random_child_b=random_brain.brain(13).hash();
  check(random_child_a!=random_parent_hash&&random_child_a!=random_child_b,
        "random-weight ablation creates independent child networks rather than copying a parent's phenotype");

  sim::World zero_world;zero_world.initialize(17,24,64,64);
  RecurrentBrainMod zero(BrainMode::ZeroOutput);zero_world.add_mod(zero);zero_world.step(6000);
  check(zero_world.living_count()==0,"zero-output brains go extinct under ordinary metabolism and resource scarcity");
  check(zero_world.energy_ledger().harvested==0&&zero_world.energy_ledger().birth_energy_issued==0,"zero-output population cannot harvest or reproduce without a functioning controller");

  uint64_t evolved_alive=0,random_alive=0,evolved_energy=0,random_energy=0,evolved_birth_energy=0,random_birth_energy=0;
  uint32_t evolved_population_wins=0,evolved_energy_wins=0;
  for(uint64_t seed=1;seed<=8;++seed){
    const Outcome evolved=run_ablation(seed,BrainMode::Evolved);
    const Outcome random=run_ablation(seed,BrainMode::RandomWeights);
    evolved_alive+=evolved.alive;random_alive+=random.alive;
    evolved_energy+=evolved.energy;random_energy+=random.energy;
    evolved_population_wins+=evolved.alive>random.alive;
    evolved_energy_wins+=evolved.energy>random.energy;
    evolved_birth_energy+=evolved.birth_energy;random_birth_energy+=random.birth_energy;
  }
  std::cout<<"ablation seeds=1..8 evolved(live/energy/birth_energy)="<<evolved_alive<<'/'<<evolved_energy<<'/'<<evolved_birth_energy
           <<" random="<<random_alive<<'/'<<random_energy<<'/'<<random_birth_energy
           <<" paired_wins(population/energy)="<<evolved_population_wins<<'/'<<evolved_energy_wins<<"\n";
  check(evolved_population_wins>=5&&evolved_energy_wins>=5,
        "inherited-and-mutated controllers beat independent random descendants in a majority of paired seeds");
  check(evolved_alive*2>=random_alive*3,"inherited-and-mutated recurrent brains out-survive independent random-weight descendants by at least 1.5x across eight paired seeds");
  check(evolved_energy*2>=random_energy*3,"evolved recurrent population retains at least 1.5 times the live energy of random-weight control");
  return failures?1:0;
}
