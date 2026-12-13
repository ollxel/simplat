#include "sim/engine.hpp"
#include "sim/render.hpp"
#include "sim/view.hpp"
#include "sim/mod_loader.hpp"
#include "sim/web.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {
uint64_t number(std::string_view s,uint64_t fallback){uint64_t n{};auto r=std::from_chars(s.data(),s.data()+s.size(),n);return r.ec==std::errc{}&&r.ptr==s.data()+s.size()?n:fallback;}
struct SweepResult {
  sim::SimulationParameters parameters{};
  double mean_population{};
  double mean_live_energy{};
  uint64_t weight_seed{};
};

const char* forensic_action(uint32_t action){static constexpr const char* names[]={"none","move","harvest","attack","share","divide","build","transfer","break"};return action<9?names[action]:"unknown";}
const char* forensic_event(sim::EventType type){switch(type){case sim::EventType::BatteryBuilt:return "battery-built";case sim::EventType::GeneratorContribution:return "generator-contribution";case sim::EventType::GeneratorCompleted:return "generator-completed";case sim::EventType::WallBuilt:return "wall-built";case sim::EventType::Birth:return "birth";case sim::EventType::Death:return "death";case sim::EventType::Kill:return "kill";case sim::EventType::EnergyFlow:return "energy-flow";default:return "event";}}
void render_forensics(const sim::World& world,uint32_t requested_agent,size_t trace_limit){
  const auto& ledger=world.energy_ledger();uint64_t end_agents=0,end_nutrients=0,end_batteries=0,end_generators=0;
  for(size_t id=0;id<world.agent_capacity();++id)if(world.alive[id]&&world.energy[id]>0)end_agents+=uint64_t(world.energy[id]);
  for(const auto& cell:world.cells){end_nutrients+=cell.energy;if(cell.block==sim::BlockType::Battery)end_batteries+=cell.block_energy;else if(cell.block==sim::BlockType::Generator)end_generators+=cell.block_energy;}
  uint64_t pending_birth_escrow=0;for(size_t id=0;id<world.agent_capacity();++id)if(world.alive[id]&&world.gestation_timer[id])pending_birth_escrow+=world.pending_birth_energy[id];
  const uint64_t sources=ledger.initial_agent_energy+ledger.initial_nutrient_energy+ledger.natural_regen+ledger.generator_output+ledger.birth_energy_issued;
  const uint64_t sinks=ledger.metabolism_spent+ledger.neural_compute_spent+ledger.failed_action_spent+ledger.movement_spent+ledger.attack_spent+ledger.break_spent+ledger.structure_energy_dissipated+ledger.wall_build_spent+ledger.battery_build_spent+ledger.generator_build_spent+ledger.reproduction_cost+ledger.death_energy_lost;
  const uint64_t stocks=end_agents+end_nutrients+end_batteries+end_generators;
  const uint64_t reproduction_net=ledger.reproduction_cost>ledger.birth_energy_issued?ledger.reproduction_cost-ledger.birth_energy_issued:0;
  const uint64_t external_spend=ledger.metabolism_spent+ledger.neural_compute_spent+ledger.failed_action_spent+ledger.movement_spent+ledger.attack_spent+ledger.break_spent+ledger.structure_energy_dissipated+ledger.wall_build_spent+ledger.battery_build_spent+ledger.generator_build_spent+reproduction_net+ledger.death_energy_lost;
  const double source_per_tick=ledger.observed_ticks?double(ledger.natural_regen+ledger.generator_output)/double(ledger.observed_ticks):0.0;
  const double spend_per_agent_tick=ledger.agent_ticks?double(external_spend)/double(ledger.agent_ticks):0.0;
  std::cout<<std::endl<<"=== SIMPLAT FORENSICS ==="<<std::endl;
  std::cout<<"seed="<<world.seed<<" tick="<<world.tick<<" live="<<world.living_count()<<" soa_capacity="<<world.agent_capacity()<<std::endl;
  std::cout<<"chronicle events="<<world.chronicle.size()<<" dropped="<<world.chronicle.dropped()<<" capacity="<<world.chronicle.capacity()<<std::endl;
  std::cout<<"resource rates: source_per_tick="<<std::fixed<<std::setprecision(3)<<source_per_tick<<" external_spend_per_agent_tick="<<spend_per_agent_tick<<" observed_agent_ticks="<<ledger.agent_ticks<<" sustainable_estimate="<<(spend_per_agent_tick>0?source_per_tick/spend_per_agent_tick:0.0)<<std::defaultfloat<<std::endl;
  std::cout<<std::endl<<"[ENERGY LEDGER] units=energy"<<std::endl;
  std::cout<<"opening: agents="<<ledger.initial_agent_energy<<" nutrient_stock="<<ledger.initial_nutrient_energy<<std::endl;
  std::cout<<"sources: natural_terrain_regen="<<ledger.natural_regen<<" generators="<<ledger.generator_output<<" total_inflow="<<ledger.natural_regen+ledger.generator_output<<std::endl;
  std::cout<<"sinks: metabolism="<<ledger.metabolism_spent<<" neural_compute="<<ledger.neural_compute_spent<<" failed_action_penalties="<<ledger.failed_action_spent<<" (idle="<<ledger.idle_metabolism_spent<<", active="<<ledger.active_metabolism_spent<<") movement="<<ledger.movement_spent<<" attack="<<ledger.attack_spent<<" break="<<ledger.break_spent<<" structure_store_dissipated="<<ledger.structure_energy_dissipated<<std::endl;
  std::cout<<"construction: walls="<<ledger.wall_build_spent<<" batteries="<<ledger.battery_build_spent<<" generator_contributions="<<ledger.generator_build_spent<<" reproduction_parent_cost="<<ledger.reproduction_cost<<" child_energy_issued="<<ledger.birth_energy_issued<<" failed_or_canceled_gestation="<<ledger.failed_birth_energy<<" pending_gestation_cost_not_yet_reissued="<<pending_birth_escrow<<std::endl;
  std::cout<<"internal transfers (not new energy): harvested="<<ledger.harvested<<" shared="<<ledger.shared<<" battery_deposit="<<ledger.battery_deposited<<" battery_draw="<<ledger.battery_withdrawn<<" generator_draw="<<ledger.generator_withdrawn<<" reproduction_net_loss="<<reproduction_net<<std::endl;
  std::cout<<"death: energy_returned_to_nutrients="<<ledger.death_energy_returned<<" dissipated="<<ledger.death_energy_lost<<std::endl;
  std::cout<<"closing stocks: agents="<<end_agents<<" nutrients="<<end_nutrients<<" battery_store="<<end_batteries<<" generator_store="<<end_generators<<" total="<<stocks<<std::endl;
  std::cout<<"ledger residual (opening+sources - sinks - closing)="<<(int64_t(sources)-int64_t(sinks)-int64_t(stocks))<<std::endl;
  std::cout<<"actions: moves="<<ledger.moves<<" harvest="<<ledger.harvest_actions<<" attacks="<<ledger.attacks<<" shares="<<ledger.shares<<" divide="<<ledger.divisions<<" builds="<<ledger.builds<<" transfers="<<ledger.transfers<<" breaks="<<ledger.breaks<<" successful="<<ledger.successful_actions<<" failed="<<ledger.failed_actions<<" idle="<<ledger.idle_actions<<std::endl;
  std::cout<<"action_intents:";for(size_t i=0;i<ledger.action_counts.size();++i)std::cout<<' '<<forensic_action(uint32_t(i))<<'='<<ledger.action_counts[i];std::cout<<std::endl;

  std::vector<uint64_t> actor_actions(world.agent_capacity(),0),actor_harvest(world.agent_capacity(),0),actor_share(world.agent_capacity(),0),actor_attack(world.agent_capacity(),0),actor_build(world.agent_capacity(),0),actor_transfer(world.agent_capacity(),0),actor_battery_deposit(world.agent_capacity(),0),actor_battery_draw(world.agent_capacity(),0),actor_generator_draw(world.agent_capacity(),0),lineage_counts(world.agent_capacity(),0);
  uint64_t action_events=0;uint32_t auto_trace=sim::invalid_id;uint64_t auto_trace_score=0;
  for(size_t i=0;i<world.chronicle.size();++i){const auto& e=world.chronicle.at(i);
    // SoA slots are recycled. Reset actor totals at each birth so leaders and
    // traces describe the current individual, not every life that used its ID.
    if(e.type==sim::EventType::Birth&&e.actor<actor_actions.size()){actor_actions[e.actor]=actor_harvest[e.actor]=actor_share[e.actor]=actor_attack[e.actor]=actor_build[e.actor]=actor_transfer[e.actor]=actor_battery_deposit[e.actor]=actor_battery_draw[e.actor]=actor_generator_draw[e.actor]=0;}
    else if(e.type==sim::EventType::AgentAction){++action_events;if(e.actor<actor_actions.size()){++actor_actions[e.actor];const uint32_t a=e.subject&0x7fffffffu;if(a==2)++actor_harvest[e.actor];else if(a==4)++actor_share[e.actor];else if(a==3)++actor_attack[e.actor];else if(a==6)++actor_build[e.actor];else if(a==7)++actor_transfer[e.actor];}}
    else if(e.type==sim::EventType::EnergyFlow&&e.actor<actor_actions.size()){if(e.subject==1)++actor_battery_deposit[e.actor];else if(e.subject==2)++actor_battery_draw[e.actor];else if(e.subject==3)++actor_generator_draw[e.actor];}
  }
  for(size_t id=0;id<actor_actions.size();++id)if(world.alive[id]&&actor_actions[id]>auto_trace_score){auto_trace_score=actor_actions[id];auto_trace=uint32_t(id);}
  std::cout<<std::endl<<"[CAUSAL TIMELINE] action_trace_events="<<action_events<<std::endl;
  if(auto_trace!=sim::invalid_id)std::cout<<"most-observed actor="<<auto_trace<<" trace_steps="<<auto_trace_score<<" lineage_label="<<world.clan_id[auto_trace]<<std::endl;
  size_t structures=0,births=0;
  for(size_t i=0;i<world.chronicle.size();++i){const auto& e=world.chronicle.at(i);
    const bool structure=e.type==sim::EventType::BatteryBuilt||e.type==sim::EventType::GeneratorContribution||e.type==sim::EventType::GeneratorCompleted||e.type==sim::EventType::WallBuilt;
    if(structure&&structures<28){++structures;std::cout<<"tick="<<e.tick<<' '<<forensic_event(e.type)<<" actor="<<e.actor<<" lineage_label="<<e.clan<<" cell=("<<e.cell%world.width<<','<<e.cell/world.width<<") energy_delta="<<e.value<<std::endl;}
    if(e.type==sim::EventType::Birth&&births<18){++births;std::cout<<"tick="<<e.tick<<" birth child="<<e.actor<<" parent="<<e.subject<<" lineage_label="<<e.clan<<" cell=("<<e.cell%world.width<<','<<e.cell/world.width<<")"<<std::endl;}
  }
  if(structures==0)std::cout<<"No battery/generator/wall construction recorded."<<std::endl;
  auto founder_of=[&](uint32_t id){uint64_t before=UINT64_MAX;for(size_t depth=0;depth<64;++depth){const sim::Event* parent=nullptr;for(size_t j=0;j<world.chronicle.size();++j){const auto& e=world.chronicle.at(j);if(e.type==sim::EventType::Birth&&e.actor==id&&e.tick<before&&(!parent||e.tick>parent->tick))parent=&e;}if(!parent)return id;id=parent->subject;before=parent->tick;}return id;};
  for(uint32_t id=0;id<world.agent_capacity();++id)if(world.alive[id]){const uint32_t founder=founder_of(id);if(founder<lineage_counts.size())++lineage_counts[founder];}
  uint32_t dominant=sim::invalid_id;for(uint32_t id=0;id<lineage_counts.size();++id)if(lineage_counts[id]&&(dominant==sim::invalid_id||lineage_counts[id]>lineage_counts[dominant]))dominant=id;
  if(dominant!=sim::invalid_id)std::cout<<"dominant_primary-parent_founder="<<dominant<<" living_descendants="<<lineage_counts[dominant]<<" (parent-A ancestry chain)"<<std::endl;
  struct ClanForensics {uint64_t live{},energy{},births{},deaths{},kills{},walls{},moves{},harvest{},attacks{},shares{},divides{},builds{},transfers{},breaks{},failed{};};
  std::vector<ClanForensics> clans(world.agent_capacity()+1);
  for(uint32_t id=0;id<world.agent_capacity();++id)if(world.alive[id]){const uint32_t clan=world.clan_id[id];if(clan<clans.size()){++clans[clan].live;clans[clan].energy+=uint64_t(std::max(0,world.energy[id]));}}
  for(size_t i=0;i<world.chronicle.size();++i){const auto& e=world.chronicle.at(i);if(!e.clan||e.clan>=clans.size())continue;auto& c=clans[e.clan];
    switch(e.type){case sim::EventType::Birth:++c.births;break;case sim::EventType::Death:++c.deaths;break;case sim::EventType::Kill:++c.kills;break;case sim::EventType::WallBuilt:++c.walls;break;case sim::EventType::AgentAction:{const uint32_t action=e.subject&0x7fffffffu;const bool ok=(e.subject&0x80000000u)!=0;if(!ok)++c.failed;switch(action){case 1:++c.moves;break;case 2:++c.harvest;break;case 3:++c.attacks;break;case 4:++c.shares;break;case 5:++c.divides;break;case 6:++c.builds;break;case 7:++c.transfers;break;case 8:++c.breaks;break;default:break;}break;}default:break;}
  }
  auto leader=[&](const char* label,const std::vector<uint64_t>& counts){uint32_t best=sim::invalid_id;uint64_t amount=0;for(uint32_t id=0;id<counts.size();++id)if(world.alive[id]&&counts[id]>amount){best=id;amount=counts[id];}if(best!=sim::invalid_id)std::cout<<label<<" agent="<<best<<" lineage_label="<<world.clan_id[best]<<" actions="<<amount<<'\n';};
  std::cout<<"\n[BEHAVIOR LEADERS]\n";leader("harvester",actor_harvest);leader("sharer",actor_share);leader("attacker",actor_attack);leader("builder",actor_build);leader("battery_depositor",actor_battery_deposit);leader("battery_drawer",actor_battery_draw);leader("generator_drawer",actor_generator_draw);
  std::cout<<"\n[INHERITED LINEAGE LABELS] label live avg_energy births deaths kills walls move harvest attack share divide build transfer break failed\n";
  for(size_t clan=1;clan<clans.size();++clan){const auto& c=clans[clan];if(c.live||c.births||c.deaths)std::cout<<clan<<' '<<c.live<<' '<<(c.live?c.energy/c.live:0)<<' '<<c.births<<' '<<c.deaths<<' '<<c.kills<<' '<<c.walls<<' '<<c.moves<<' '<<c.harvest<<' '<<c.attacks<<' '<<c.shares<<' '<<c.divides<<' '<<c.builds<<' '<<c.transfers<<' '<<c.breaks<<' '<<c.failed<<'\n';}

  const uint32_t trace=requested_agent<world.agent_capacity()?requested_agent:auto_trace;
  if(trace!=sim::invalid_id){std::cout<<std::endl<<"[AGENT TRACE] id="<<trace<<" alive="<<unsigned(world.alive[trace])<<" lineage_label="<<world.clan_id[trace]<<" energy="<<world.energy[trace]<<" pos=("<<world.pos_x[trace]<<','<<world.pos_y[trace]<<')'<<std::endl;size_t life_start=0;for(size_t i=0;i<world.chronicle.size();++i){const auto& e=world.chronicle.at(i);if(e.type==sim::EventType::Birth&&e.actor==trace)life_start=i+1;}size_t matching=0;for(size_t i=life_start;i<world.chronicle.size();++i)if(world.chronicle.at(i).type==sim::EventType::AgentAction&&world.chronicle.at(i).actor==trace)++matching;size_t skip=matching>trace_limit?matching-trace_limit:0;size_t seen=0;std::array<uint32_t,32> recent_move_cells;recent_move_cells.fill(sim::invalid_id);size_t recent_move_cursor=0;uint64_t revisits=0,oscillations=0;int32_t two_back_x=-1,two_back_y=-1,last_x=-1,last_y=-1;
    for(size_t i=life_start;i<world.chronicle.size();++i){const auto& e=world.chronicle.at(i);if(e.type!=sim::EventType::AgentAction||e.actor!=trace)continue;if(seen++<skip)continue;const uint32_t action=e.subject&0x7fffffffu;const bool ok=(e.subject&0x80000000u)!=0;const int32_t x=int32_t(e.cell%world.width),y=int32_t(e.cell/world.width);if(action==1&&ok){const uint32_t ci=uint32_t(y)*world.width+uint32_t(x);for(uint32_t prior:recent_move_cells)if(prior==ci){++revisits;break;}recent_move_cells[recent_move_cursor]=ci;recent_move_cursor=(recent_move_cursor+1)%recent_move_cells.size();if(x==two_back_x&&y==two_back_y)++oscillations;two_back_x=last_x;two_back_y=last_y;last_x=x;last_y=y;}std::cout<<"tick="<<e.tick<<' '<<forensic_action(action)<<" result="<<(ok?"ok":"failed")<<" dE="<<e.value<<" pos=("<<x<<','<<y<<')'<<std::endl;}
    std::cout<<"trace revisits_last32_successful_moves="<<revisits<<" move-return_A-B-A="<<oscillations<<"; per-agent actions="<<actor_actions[trace]<<" harvest="<<actor_harvest[trace]<<" share="<<actor_share[trace]<<" attack="<<actor_attack[trace]<<" build="<<actor_build[trace]<<" transfer="<<actor_transfer[trace]<<std::endl;
    std::cout<<"brain{";world.inspect_mods(trace,std::cout);std::cout<<'}'<<std::endl;
  }
  std::cout<<"=== END FORENSICS ==="<<std::endl;
}
bool run_sweep(uint64_t seed,uint32_t agents,uint16_t width,uint16_t height,uint32_t ticks,uint32_t trials,size_t top){
  constexpr std::array<uint16_t,4> regen_periods{48,64,80,96};constexpr std::array<uint16_t,2> metabolism_periods{2,3};constexpr std::array<uint16_t,2> birth_costs{1000,1200};std::vector<SweepResult> results;results.reserve(16);
  for(uint16_t regen:regen_periods)for(uint16_t metabolism:metabolism_periods)for(uint16_t birth_cost:birth_costs){SweepResult result;result.parameters.nutrient_regen_period=regen;result.parameters.base_metabolism_period=metabolism;result.parameters.division_energy_threshold=birth_cost;result.parameters.generator_output_per_tick=0;result.weight_seed=seed;
    for(uint32_t trial=0;trial<trials;++trial){sim::World world;world.parameters=result.parameters;world.weight_seed=seed+trial;try{world.initialize(seed,agents,width,height);}catch(const std::exception& e){std::cerr<<"sweep config: "<<e.what()<<'\n';return false;}sim::ModLoader mods;
#ifdef SIMPLAT_MOD_LIB_DIR
      mods.add_library_path(SIMPLAT_MOD_LIB_DIR);
#endif
#ifdef SIMPLAT_MOD_DIR
      std::string error;if(!mods.load_directory(SIMPLAT_MOD_DIR,world,error)){std::cerr<<"sweep mod loader: "<<error<<'\n';return false;}
#endif
      world.step(ticks);
      result.mean_population+=double(world.living_count());
      uint64_t live_energy=0;
      for(size_t id=0;id<world.alive.size();++id)if(world.alive[id])live_energy+=uint64_t(std::max(0,world.energy[id]));
      result.mean_live_energy+=double(live_energy);
    }
    const double n=double(trials);result.mean_population/=n;result.mean_live_energy/=n;results.push_back(result);
  }
  // Ecology sweep ranks the actual outcome only: retained population first,
  // then the energy still held by living agents. It has no action-count bonuses.
  std::sort(results.begin(),results.end(),[](const SweepResult& a,const SweepResult& b){
    if(a.mean_population!=b.mean_population)return a.mean_population>b.mean_population;
    return a.mean_live_energy>b.mean_live_energy;
  });
  std::cout<<"Deterministic recurrent ecology sweep ticks="<<ticks<<" trials="<<trials<<" agents="<<agents<<" world="<<width<<'x'<<height<<" seed="<<seed<<"\nrank mean_population mean_live_energy regen_period metabolism_period birth_cost\n"<<std::fixed<<std::setprecision(2);
  for(size_t i=0;i<std::min(top,results.size());++i){const auto& r=results[i];std::cout<<i+1<<' '<<r.mean_population<<' '<<r.mean_live_energy<<' '<<r.parameters.nutrient_regen_period<<' '<<r.parameters.base_metabolism_period<<' '<<r.parameters.division_energy_threshold<<"\n  replay: ./build/simplat --seed "<<seed<<" --weight-seed "<<r.weight_seed<<" --agents "<<agents<<" --size "<<width<<'x'<<height<<" --brain --batch "<<ticks<<" --nutrient-regen-period "<<r.parameters.nutrient_regen_period<<" --metabolism-period "<<r.parameters.base_metabolism_period<<" --birth-threshold "<<r.parameters.division_energy_threshold<<'\n';}
  return true;
}
}

int main(int argc,char** argv){
  uint64_t seed=1,weight_seed=UINT64_MAX;uint32_t agents=1000,ticks=0,trials=2;uint16_t w=sim::map_width,h=sim::map_height;size_t top=8;
  bool batch=false,gui=false,web=false,cli=false,brain_enabled=false,story=false,sweep=false,forensics=false,agents_set=false,size_set=false,weight_seed_set=false;uint32_t trace_agent=sim::invalid_id;size_t trace_limit=100;uint16_t web_port=8765;size_t story_years=10;sim::SimulationParameters parameters{};
  for(int i=1;i<argc;++i){std::string_view a(argv[i]);
    if(a=="--help"||a=="-h"){std::cout<<"simplat [--seed N] [--agents N] [--size WxH] [--brain] [--tui|--cli|--web [PORT]]\n"<<"  --brain                   enable inherited/mutated recurrent neural controllers\n"<<"  --neat                    deprecated alias for --brain\n"<<"  --batch N                 run N ticks and print status\n"<<"  --forensics               run 10000 ticks with full energy/causal/action capture\n"<<"  --forensics-ticks N       forensic run for N ticks\n"<<"  --trace-agent ID          trace this agent instead of the most active actor\n"<<"  --trace-limit N           retain this many recent actions for the trace (default 100)\n"<<"  --nutrient-regen-period N set natural energy regeneration interval (default 64)\n"<<"  --birth-threshold N      energy at which an agent escrows half its energy for offspring (default 2400)\n"<<"  --birth-cost N           deprecated alias for --birth-threshold\n"<<"  --sweep                   compare scarcity/birth parameters by final population and live energy\n"<<"  --ticks N --trials N --top N configure the deterministic sweep\n";return 0;}
    if(a=="--forensics") {forensics=true;batch=true;} else if(a=="--forensics-ticks"&&i+1<argc){forensics=true;batch=true;ticks=uint32_t(number(argv[++i],10000));}else if(a=="--trace-agent"&&i+1<argc)trace_agent=uint32_t(number(argv[++i],sim::invalid_id));else if(a=="--trace-limit"&&i+1<argc)trace_limit=size_t(number(argv[++i],trace_limit));
    else if(a=="--gui"||a=="--view"||a=="--tui")gui=true;else if(a=="--cli")cli=true;else if(a=="--web"){web=true;if(i+1<argc&&argv[i+1][0]!='-')web_port=uint16_t(std::clamp<uint64_t>(number(argv[++i],8765),1,65535));}else if(a=="--port"&&i+1<argc)web_port=uint16_t(std::clamp<uint64_t>(number(argv[++i],8765),1,65535));else if(a=="--brain"||a=="--neat")brain_enabled=true;else if(a=="--sweep"||a=="--autotune")sweep=true;
    else if(a=="--story"){story=true;if(i+1<argc&&argv[i+1][0]!='-')story_years=size_t(number(argv[++i],10));}
    else if(a=="--batch"){batch=true;if(i+1<argc&&argv[i+1][0]!='-')ticks=uint32_t(number(argv[++i],1000));}
    else if(a=="--ticks"&&i+1<argc)ticks=uint32_t(number(argv[++i],ticks));else if(a=="--trials"&&i+1<argc)trials=uint32_t(number(argv[++i],trials));else if(a=="--top"&&i+1<argc)top=size_t(number(argv[++i],top));
    else if((a=="--nutrient-regen-period"||a=="--natural-regen")&&i+1<argc)parameters.nutrient_regen_period=uint16_t(std::clamp<uint64_t>(number(argv[++i],parameters.nutrient_regen_period),1,UINT16_MAX));
    else if(a=="--metabolism-period"&&i+1<argc)parameters.base_metabolism_period=uint16_t(std::clamp<uint64_t>(number(argv[++i],parameters.base_metabolism_period),1,UINT16_MAX));
    else if((a=="--birth-threshold"||a=="--birth-cost")&&i+1<argc)parameters.division_energy_threshold=uint16_t(std::clamp<uint64_t>(number(argv[++i],parameters.division_energy_threshold),1,UINT16_MAX));
    else if(a=="--wall-build-cost"&&i+1<argc)parameters.wall_build_cost=uint16_t(std::clamp<uint64_t>(number(argv[++i],parameters.wall_build_cost),1,UINT16_MAX));
    else if(a=="--battery-build-cost"&&i+1<argc)parameters.battery_build_cost=uint16_t(std::clamp<uint64_t>(number(argv[++i],parameters.battery_build_cost),1,UINT16_MAX));
    else if(a=="--generator-build-cost"&&i+1<argc)parameters.generator_build_cost=uint16_t(std::clamp<uint64_t>(number(argv[++i],parameters.generator_build_cost),1,UINT16_MAX));
    else if(a=="--generator-output"&&i+1<argc){++i;std::cerr<<"note: passive generator output is disabled; the legacy output parameter is ignored\n";}
    else if(a=="--generator-contribution"&&i+1<argc)parameters.generator_contribution=uint16_t(std::clamp<uint64_t>(number(argv[++i],parameters.generator_contribution),1,UINT16_MAX));
    else if(a=="--build-cooldown"&&i+1<argc)parameters.build_cooldown_ticks=uint16_t(std::clamp<uint64_t>(number(argv[++i],parameters.build_cooldown_ticks),1,UINT16_MAX));
    else if(a=="--birth-cooldown"&&i+1<argc)parameters.birth_cooldown_ticks=uint16_t(std::clamp<uint64_t>(number(argv[++i],parameters.birth_cooldown_ticks),1,UINT16_MAX));
    else if(a=="--transfer-rate"&&i+1<argc)parameters.transfer_rate=uint16_t(std::clamp<uint64_t>(number(argv[++i],parameters.transfer_rate),1,UINT16_MAX));
    else if(a=="--size"&&i+1<argc){size_set=true;std::string_view v(argv[++i]);size_t x=v.find('x');if(x!=v.npos){w=uint16_t(number(v.substr(0,x),w));h=uint16_t(number(v.substr(x+1),h));}}
    else if(a=="--agents"&&i+1<argc){agents_set=true;agents=uint32_t(number(argv[++i],agents));}else if(a=="--seed"&&i+1<argc)seed=number(argv[++i],seed);else if(a=="--weight-seed"&&i+1<argc){weight_seed_set=true;weight_seed=number(argv[++i],0);}else if(a.size()&&a[0]!='-')seed=number(a,seed);
  }
  if(cli){batch=false;gui=false;web=false;}if(forensics&&!ticks)ticks=10000;
  if(sweep){if(!agents_set)agents=64;if(!size_set){w=64;h=64;}ticks=ticks?ticks:4000;trials=std::max(1u,trials);top=std::clamp<size_t>(top,1,32);return run_sweep(seed,agents,w,h,ticks,trials,top)?0:2;}
  sim::World world;world.parameters=parameters;if(weight_seed_set)world.weight_seed=weight_seed;try{world.initialize(seed,agents,w,h);}catch(const std::exception& e){std::cerr<<"configuration error: "<<e.what()<<'\n';return 2;}
  sim::ModLoader mods;if(!brain_enabled)mods.skip_id("sim.recurrent_brain");std::string mod_error;
#ifdef SIMPLAT_MOD_LIB_DIR
  mods.add_library_path(SIMPLAT_MOD_LIB_DIR);
#endif
#ifdef SIMPLAT_MOD_DIR
  if(!mods.load_directory(SIMPLAT_MOD_DIR,world,mod_error))std::cerr<<"mod loader: "<<mod_error<<'\n';
#endif
  for(const auto& diagnostic:mods.diagnostics())std::cerr<<"mod note: "<<diagnostic<<'\n';
  if(forensics){world.enable_forensic_capture(ticks);world.step(ticks);sim::render_status(world,std::cout);render_forensics(world,trace_agent,trace_limit);if(brain_enabled)world.log_mods(std::cout);return 0;}
  if(batch){if(!ticks)ticks=1000;world.step(ticks);sim::render_status(world,std::cout);if(story)sim::render_story(world,std::cout,story_years);if(brain_enabled)world.log_mods(std::cout);return 0;}if(web)return sim::run_web(world,web_port);if(gui){sim::run_view(world);return 0;}
  std::cout<<"simplat swarm seed="<<seed<<" agents="<<agents<<" world="<<w<<'x'<<h<<" commands: help, step/run, inspect, story, brain, tui/gui, web, quit\n";
  std::string line;while(std::cout<<"> "&&std::getline(std::cin,line)){
    if(line=="quit"||line=="q")break;
    if(line=="help")std::cout<<"step [N] | run [N] | status | map | log [N] | story [N] | inspect ID | brain | tui/gui | web | save PATH | load PATH | quit\n";
    else if(line=="status")sim::render_status(world,std::cout);else if(line=="map")sim::render_map(world,std::cout);
    else if(line.rfind("step",0)==0||line.rfind("run",0)==0){size_t p=line.find(' ');const uint32_t n=uint32_t(p==line.npos?1:number(std::string_view(line).substr(p+1),1));world.step(n);sim::render_status(world,std::cout);}
    else if(line=="log"||line.rfind("log ",0)==0){size_t p=line.find(' ');const size_t n=p==line.npos?20:size_t(number(std::string_view(line).substr(p+1),20));sim::render_chronicle(world,std::cout,n);}
    else if(line=="story"||line.rfind("story ",0)==0){size_t p=line.find(' ');sim::render_story(world,std::cout,p==line.npos?10:size_t(number(std::string_view(line).substr(p+1),10)));}
    else if(line=="inspect"||line.rfind("inspect ",0)==0){std::istringstream input(line);std::string command,id_text,extra;uint64_t id{};if((input>>command>>id_text)&&!(input>>extra)){const auto parsed=std::from_chars(id_text.data(),id_text.data()+id_text.size(),id);if(parsed.ec!=std::errc{}||parsed.ptr!=id_text.data()+id_text.size())std::cout<<"usage: inspect ID\n";else if(id>=world.agent_capacity())sim::inspect_agent(world,sim::invalid_id,std::cout);else sim::inspect_agent(world,sim::Id(id),std::cout);}else std::cout<<"usage: inspect ID\n";}
    else if(line=="brain")world.log_mods(std::cout);
    else if(line=="gui"||line=="tui"||line=="view"){sim::run_view(world);std::cout<<"Returned to CLI at tick "<<world.tick<<'\n';}
    else if(line=="web"){const int result=sim::run_web(world,web_port);std::cout<<"Returned to CLI at tick "<<world.tick<<" (web exit "<<result<<")\n";}
    else if(line.rfind("save ",0)==0){std::string error;if(world.save(std::string(line.substr(5)),error))std::cout<<"saved\n";else std::cout<<"error: "<<error<<'\n';}
    else if(line.rfind("load ",0)==0){std::string error;if(world.load(std::string(line.substr(5)),error))std::cout<<"loaded\n";else std::cout<<"error: "<<error<<'\n';}
    else if(!line.empty())std::cout<<"unknown command; type help\n";
  }
}
