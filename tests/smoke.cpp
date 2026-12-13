#include "sim/engine.hpp"
#include <algorithm>
#include <filesystem>
#include <iostream>
#include <string>

namespace {
int failures=0;
void check(bool value,const char* message){if(!value){std::cerr<<"FAIL: "<<message<<'\n';++failures;}}
void clear_cells(sim::World& world){
  for(auto& c:world.cells){c.terrain=sim::Terrain::Ground;c.obstacle_hp=0;c.energy=0;c.fertility=0;c.block=sim::BlockType::Empty;c.block_hp=0;c.generator_progress=0;c.generator_active=0;c.block_energy=0;}
}
}

int main(){
  sim::World a,b;a.initialize(41,8,32,32);b.initialize(41,8,32,32);
  a.step(160);b.step(160);
  check(a.state_hash()==b.state_hash(),"same-seed action arbitration and resource evolution are deterministic");

  uint32_t first_agent_wins=0,second_agent_wins=0;
  for(uint64_t seed=1;seed<=32;++seed){
    sim::World conflict;conflict.initialize(seed,2,16,16);clear_cells(conflict);
    conflict.pos_x[0]=5;conflict.pos_y[0]=4;conflict.pos_x[1]=4;conflict.pos_y[1]=5;
    conflict.energy[0]=conflict.energy[1]=2000;
    conflict.dispatch_intent(0,{uint32_t(sim::Action::Move),sim::invalid_id,256}); // south
    conflict.dispatch_intent(1,{uint32_t(sim::Action::Move),sim::invalid_id,1});   // east
    conflict.step();
    if(conflict.pos_x[0]==5&&conflict.pos_y[0]==5)++first_agent_wins;
    if(conflict.pos_x[1]==5&&conflict.pos_y[1]==5)++second_agent_wins;
  }
  check(first_agent_wins>0&&second_agent_wins>0,
        "hash-shuffled action arbitration does not give the lowest agent ID a fixed first claim");

  sim::World harvest;harvest.initialize(101,1,16,16);clear_cells(harvest);harvest.pos_x[0]=5;harvest.pos_y[0]=5;harvest.energy[0]=1000;
  const uint32_t adjacent=5u*harvest.width+6u;harvest.cells[adjacent].energy=300;
  harvest.dispatch_intent(0,{uint32_t(sim::Action::Harvest),adjacent,0});harvest.step();
  check(harvest.energy_ledger().harvested==300,"harvesting transfers real energy from a cardinally adjacent tile");
  check(harvest.energy[0]==1299,"local harvest is credited after the real metabolism debit");

  sim::World distant;distant.initialize(102,1,16,16);clear_cells(distant);distant.pos_x[0]=5;distant.pos_y[0]=5;distant.energy[0]=1000;
  const uint32_t two_away=5u*distant.width+7u;distant.cells[two_away].energy=500;
  for(int attempt=0;attempt<4;++attempt){distant.dispatch_intent(0,{uint32_t(sim::Action::Harvest),two_away,0});distant.step();}
  check(distant.energy_ledger().harvested==0&&distant.cells[two_away].energy==500,"harvest cannot teleport energy from beyond the local neighborhood");
  check(distant.energy_ledger().failed_action_spent==1&&distant.failed_action_remainder[0]==0,"four invalid nonlocal harvests consume one real energy unit through a deterministic fractional penalty");
  sim::World fractional_failure;fractional_failure.initialize(1023,1,16,16);clear_cells(fractional_failure);fractional_failure.pos_x[0]=5;fractional_failure.pos_y[0]=5;fractional_failure.energy[0]=1000;
  for(int attempt=0;attempt<2;++attempt){fractional_failure.dispatch_intent(0,{uint32_t(sim::Action::Harvest),two_away,0});fractional_failure.step();}
  const auto fractional_path=std::filesystem::temp_directory_path()/"simplat-failed-action-remainder.snapshot";
  sim::World fractional_restored;std::string fractional_error;
  check(fractional_failure.failed_action_remainder[0]==500&&fractional_failure.energy_ledger().failed_action_spent==0,"two invalid actions accumulate half an energy unit without rounding it away");
  check(fractional_failure.save(fractional_path,fractional_error)&&fractional_restored.load(fractional_path,fractional_error)&&fractional_restored.state_hash()==fractional_failure.state_hash()&&fractional_restored.failed_action_remainder[0]==500,"snapshot round-trip preserves fractional invalid-action energy cost");
  std::filesystem::remove(fractional_path);
  sim::World patch_sensor;patch_sensor.initialize(1021,1,16,16);clear_cells(patch_sensor);patch_sensor.pos_x[0]=5;patch_sensor.pos_y[0]=5;patch_sensor.cells[5u*patch_sensor.width+8u].energy=900;sim::AgentView patch_view;patch_sensor.fill_agent_view(0,patch_view);
  check(patch_view.nearest_patch_cell==5u*patch_sensor.width+8u&&patch_view.nearest_patch_distance==3,"controller can sense the direction and range of a visible resource patch without remote harvesting");
  check(patch_view.nearest_energy_cell==sim::invalid_id,"long-range patch sensing does not relax the local harvest target");

  sim::World share;share.initialize(103,2,16,16);clear_cells(share);share.pos_x[0]=5;share.pos_y[0]=5;share.pos_x[1]=6;share.pos_y[1]=5;
  share.clan_id[0]=1;share.clan_id[1]=2;share.energy[0]=2200;share.energy[1]=1000;
  share.dispatch_intent(0,{uint32_t(sim::Action::Share),1,200});share.step();
  check(share.energy_ledger().shared==200,"energy sharing is an ordinary local interaction, not a same-clan privilege");

  sim::World same_clan,other_clan;same_clan.initialize(104,2,16,16);other_clan.initialize(104,2,16,16);
  for(sim::World* w:{&same_clan,&other_clan}){clear_cells(*w);w->pos_x[0]=5;w->pos_y[0]=5;w->pos_x[1]=6;w->pos_y[1]=5;w->energy[0]=w->energy[1]=2000;w->strength[0]=100;w->hp[1]=100;}
  same_clan.clan_id[0]=same_clan.clan_id[1]=7;other_clan.clan_id[0]=7;other_clan.clan_id[1]=8;
  same_clan.dispatch_intent(0,{uint32_t(sim::Action::Attack),1,0});other_clan.dispatch_intent(0,{uint32_t(sim::Action::Attack),1,0});
  same_clan.step();other_clan.step();
  check(same_clan.hp[1]==other_clan.hp[1]&&same_clan.energy_ledger().attacks==1,"clan identity does not grant combat immunity");

  sim::World kin_cost,unrelated_cost;kin_cost.initialize(105,3,16,16);unrelated_cost.initialize(105,3,16,16);
  for(sim::World* w:{&kin_cost,&unrelated_cost}){clear_cells(*w);w->pos_x[0]=5;w->pos_y[0]=5;w->pos_x[1]=6;w->pos_y[1]=5;w->pos_x[2]=6;w->pos_y[2]=6;w->energy[0]=w->energy[1]=w->energy[2]=2000;}
  kin_cost.clan_id[0]=kin_cost.clan_id[1]=kin_cost.clan_id[2]=1;unrelated_cost.clan_id[0]=1;unrelated_cost.clan_id[1]=2;unrelated_cost.clan_id[2]=3;
  kin_cost.step(20);unrelated_cost.step(20);
  check(kin_cost.energy==unrelated_cost.energy,"kin labels do not change metabolism or create free group upkeep");

  sim::World divide;divide.initialize(106,1,16,16);clear_cells(divide);divide.pos_x[0]=7;divide.pos_y[0]=7;divide.energy[0]=3000;
  divide.parameters.division_energy_threshold=1200;divide.parameters.gestation_ticks=1;divide.parameters.birth_cooldown_ticks=10;
  divide.dispatch_intent(0,{uint32_t(sim::Action::Divide),sim::invalid_id,0});divide.step();
  sim::Id child=sim::invalid_id;for(sim::Id id=1;id<divide.agent_capacity();++id)if(divide.alive[id]){child=id;break;}
  check(child!=sim::invalid_id,"energy-threshold division creates offspring without a global carrying-capacity gate");
  if(child!=sim::invalid_id){const uint32_t ci=uint32_t(divide.pos_y[child])*divide.width+uint32_t(divide.pos_x[child]);check(divide.cell_occupied(ci),"spawn updates occupancy immediately in the birth tick");check(divide.energy[child]>0&&divide.energy_ledger().birth_energy_issued==uint64_t(divide.energy[child]),"offspring receive an actual share of parent energy");}

  sim::World pending;pending.initialize(107,1,16,16);clear_cells(pending);pending.pos_x[0]=7;pending.pos_y[0]=7;pending.energy[0]=3000;
  pending.parameters.division_energy_threshold=1200;pending.parameters.gestation_ticks=5;pending.parameters.birth_cooldown_ticks=10;
  pending.dispatch_intent(0,{uint32_t(sim::Action::Divide),sim::invalid_id,0});pending.step();
  check(pending.pending_birth_energy[0]>0,"gestation retains the paid offspring energy share");
  const auto snapshot=std::filesystem::temp_directory_path()/"simplat-rnn-pending.snapshot";
  sim::World restored;std::string error;check(pending.save(snapshot,error)&&restored.load(snapshot,error),"snapshot persists the pending offspring transfer");
  if(restored.agent_capacity()){
    check(restored.state_hash()==pending.state_hash(),"snapshot round-trip preserves recurrent-era SoA and pending-birth state");
    check(restored.cell_occupied(7u*restored.width+7u),"snapshot load invalidates the founder occupancy cache so loaded SoA coordinates are queried immediately");
  }
  pending.step(4);restored.step(4);check(restored.state_hash()==pending.state_hash(),"resuming a pending gestation remains deterministic after restore");
  std::error_code ec;std::filesystem::remove(snapshot,ec);

  sim::World structures;structures.initialize(108,0,32,32);clear_cells(structures);
  bool unbounded_sites=true;for(uint32_t n=0;n<12;++n){const uint32_t ci=8u*structures.width+8u+n;unbounded_sites&=structures.can_build_structure(sim::BlockType::Battery,ci);structures.cells[ci].block=sim::BlockType::Battery;}
  check(unbounded_sites,"paid structures have no hidden map-area or spacing quota");
  const uint32_t wall_candidate=20u*structures.width+24u;
  for(uint32_t n=0;n<8;++n)structures.cells[(20u+n/4u)*structures.width+20u+n%4u].block=sim::BlockType::Wall;
  check(structures.can_build_wall(wall_candidate),"wall placement is not blocked by an artificial segment quota");

  sim::World generator;generator.initialize(109,0,16,16);clear_cells(generator);auto& g=generator.cells[8u*generator.width+8u];g.block=sim::BlockType::Generator;g.generator_active=1;g.block_energy=500;
  generator.step(100);check(generator.energy_ledger().generator_output==0&&g.block_energy==500,"generators cannot create passive free energy");

  return failures?1:0;
}
