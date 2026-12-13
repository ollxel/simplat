#include "sim/engine.hpp"
#include "sim/render.hpp"
#include "sim/view.hpp"
#include "sim/mod_loader.hpp"
#include "sim/web.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {
uint64_t number(std::string_view s,uint64_t fallback){uint64_t n{};auto r=std::from_chars(s.data(),s.data()+s.size(),n);return r.ec==std::errc{}&&r.ptr==s.data()+s.size()?n:fallback;}
double real_number(std::string_view s,double fallback){std::string value(s);char* end=nullptr;const double result=std::strtod(value.c_str(),&end);return end==value.c_str()+value.size()?result:fallback;}

struct SweepCounters final:sim::Mod {
  uint64_t births{},deaths{},attacks{},kills{},shares{},generators{},batteries{},breaches{},walls{};
  std::string_view name()const noexcept override{return "simplat.swarm_metrics";}
  void on_tick(sim::World&,uint64_t)override{}
  void on_event(sim::World&,const sim::Event& e)override{switch(e.type){case sim::EventType::Birth:++births;break;case sim::EventType::Death:++deaths;break;case sim::EventType::Attack:++attacks;break;case sim::EventType::Kill:++kills;break;case sim::EventType::Share:++shares;break;case sim::EventType::GeneratorCompleted:++generators;break;case sim::EventType::BatteryBuilt:++batteries;break;case sim::EventType::BatteryBreached:++breaches;break;case sim::EventType::WallBuilt:++walls;break;default:break;}}
  uint64_t state_hash()const noexcept override{return sim::mix64(births^deaths<<8^attacks<<16^kills<<24^shares<<32^generators<<40^batteries<<44^breaches<<48^walls<<52);}
};
struct SweepResult {sim::SimulationParameters parameters{};double score{},start{},end{},births{},deaths{},attacks{},kills{},shares{},generators{},batteries{},breaches{},walls{},actions{},species{},fitness{};uint64_t weight_seed{};};
struct NeatStats {double actions{},species{},fitness{};};
NeatStats neat_stats(const sim::World& world){std::ostringstream text;world.log_mods(text);std::istringstream input(text.str());std::string token;NeatStats stats;bool actions=false;while(input>>token){if(token=="actions"){actions=true;continue;}const size_t equal=token.find('=');if(equal==std::string::npos)continue;const std::string_view key(token.data(),equal),value(token.data()+equal+1,token.size()-equal-1);if(key=="species")stats.species=double(number(value,0));else if(key=="top"){const size_t colon=value.find(':');if(colon!=value.npos)stats.fitness=real_number(value.substr(colon+1),0);}else if(actions&&key!="diversity"&&number(value,0)>0)stats.actions+=1;}return stats;}
double swarm_score(double ratio,double births,double deaths,double start,double shares,double attacks,double actions,double generators,double batteries,double breaches){double score=70;if(ratio<0.5)score-=50+(0.5-ratio)*80;else if(ratio<0.75)score-=(0.75-ratio)*100;else if(ratio>2.0)score-=50+(ratio-2.0)*40;else if(ratio>1.25)score-=(ratio-1.25)*80;score+=std::min(12.0,std::min(births,deaths)/std::max(1.0,start)*20);score+=std::min(8.0,shares/std::max(1.0,start)*2);score+=std::min(8.0,(attacks+births*0.1)/std::max(1.0,start));score+=std::clamp(actions,0.0,14.0)/14.0*8;score+=std::min(4.0,generators*0.5+batteries*0.1+breaches*0.2);return std::clamp(score,0.0,100.0);}
bool run_sweep(uint64_t seed,uint32_t agents,uint16_t width,uint16_t height,uint32_t ticks,uint32_t trials,size_t top){
  constexpr std::array<uint16_t,4> regen_periods{6,8,10,12};constexpr std::array<uint16_t,2> metabolism_periods{2,3};constexpr std::array<uint16_t,2> birth_costs{600,900};constexpr std::array<uint16_t,2> generator_outputs{1,3};std::vector<SweepResult> results;results.reserve(32);
  for(uint16_t regen:regen_periods)for(uint16_t metabolism:metabolism_periods)for(uint16_t birth_cost:birth_costs)for(uint16_t output:generator_outputs){SweepResult result;result.parameters.nutrient_regen_period=regen;result.parameters.base_metabolism_period=metabolism;result.parameters.birth_energy_cost=birth_cost;result.parameters.generator_output_per_tick=output;result.weight_seed=seed;
    for(uint32_t trial=0;trial<trials;++trial){sim::World world;world.parameters=result.parameters;world.weight_seed=seed+trial;try{world.initialize(seed,agents,width,height);}catch(const std::exception& e){std::cerr<<"sweep config: "<<e.what()<<'\n';return false;}SweepCounters counters;world.add_mod(counters);sim::ModLoader mods;
#ifdef SIMPLAT_MOD_LIB_DIR
      mods.add_library_path(SIMPLAT_MOD_LIB_DIR);
#endif
#ifdef SIMPLAT_MOD_DIR
      std::string error;if(!mods.load_directory(SIMPLAT_MOD_DIR,world,error)){std::cerr<<"sweep mod loader: "<<error<<'\n';return false;}
#endif
      const double start=double(agents);world.step(ticks);const double end=double(world.living_count());const NeatStats neat=neat_stats(world);const double ratio=end/std::max(1.0,start);result.score+=swarm_score(ratio,counters.births,counters.deaths,start,counters.shares,counters.attacks+counters.kills,neat.actions,counters.generators,counters.batteries,counters.breaches);result.start+=start;result.end+=end;result.births+=counters.births;result.deaths+=counters.deaths;result.attacks+=counters.attacks;result.kills+=counters.kills;result.shares+=counters.shares;result.generators+=counters.generators;result.batteries+=counters.batteries;result.breaches+=counters.breaches;result.walls+=counters.walls;result.actions+=neat.actions;result.species+=neat.species;result.fitness+=neat.fitness;}
    const double n=double(trials);result.score/=n;result.start/=n;result.end/=n;result.births/=n;result.deaths/=n;result.attacks/=n;result.kills/=n;result.shares/=n;result.generators/=n;result.batteries/=n;result.breaches/=n;result.walls/=n;result.actions/=n;result.species/=n;result.fitness/=n;results.push_back(result);}
  std::sort(results.begin(),results.end(),[](const SweepResult& a,const SweepResult& b){if(a.score!=b.score)return a.score>b.score;return a.end>b.end;});
  std::cout<<"Deterministic swarm ecology sweep ticks="<<ticks<<" trials="<<trials<<" agents="<<agents<<" world="<<width<<'x'<<height<<" seed="<<seed<<"\nrank score population births deaths attacks kills shares generators batteries breaches walls actions species top_fitness regen_period metabolism_period birth_cost generator_output\n"<<std::fixed<<std::setprecision(2);
  for(size_t i=0;i<std::min(top,results.size());++i){const auto& r=results[i];std::cout<<i+1<<' '<<r.score<<' '<<r.start<<"->"<<r.end<<' '<<r.births<<' '<<r.deaths<<' '<<r.attacks<<' '<<r.kills<<' '<<r.shares<<' '<<r.generators<<' '<<r.batteries<<' '<<r.breaches<<' '<<r.walls<<' '<<r.actions<<"/14 "<<r.species<<' '<<r.fitness<<' '<<r.parameters.nutrient_regen_period<<' '<<r.parameters.base_metabolism_period<<' '<<r.parameters.birth_energy_cost<<' '<<r.parameters.generator_output_per_tick<<"\n  replay: ./build/simplat --seed "<<seed<<" --weight-seed "<<r.weight_seed<<" --agents "<<agents<<" --size "<<width<<'x'<<height<<" --neat --batch "<<ticks<<" --nutrient-regen-period "<<r.parameters.nutrient_regen_period<<" --metabolism-period "<<r.parameters.base_metabolism_period<<" --birth-cost "<<r.parameters.birth_energy_cost<<" --generator-output "<<r.parameters.generator_output_per_tick<<'\n';}
  return true;
}
}

int main(int argc,char** argv){
  uint64_t seed=1,weight_seed=UINT64_MAX;uint32_t agents=1000,ticks=0,trials=2;uint16_t w=sim::map_width,h=sim::map_height;size_t top=8;
  bool batch=false,gui=false,web=false,cli=false,neat=false,story=false,sweep=false,agents_set=false,size_set=false,weight_seed_set=false;uint16_t web_port=8765;size_t story_years=10;sim::SimulationParameters parameters{};
  for(int i=1;i<argc;++i){std::string_view a(argv[i]);
    if(a=="--gui"||a=="--view"||a=="--tui")gui=true;else if(a=="--cli")cli=true;else if(a=="--web"){web=true;if(i+1<argc&&argv[i+1][0]!='-')web_port=uint16_t(std::clamp<uint64_t>(number(argv[++i],8765),1,65535));}else if(a=="--port"&&i+1<argc)web_port=uint16_t(std::clamp<uint64_t>(number(argv[++i],8765),1,65535));else if(a=="--neat")neat=true;else if(a=="--sweep"||a=="--autotune")sweep=true;
    else if(a=="--story"){story=true;if(i+1<argc&&argv[i+1][0]!='-')story_years=size_t(number(argv[++i],10));}
    else if(a=="--batch"){batch=true;if(i+1<argc&&argv[i+1][0]!='-')ticks=uint32_t(number(argv[++i],1000));}
    else if(a=="--ticks"&&i+1<argc)ticks=uint32_t(number(argv[++i],ticks));else if(a=="--trials"&&i+1<argc)trials=uint32_t(number(argv[++i],trials));else if(a=="--top"&&i+1<argc)top=size_t(number(argv[++i],top));
    else if((a=="--nutrient-regen-period"||a=="--natural-regen")&&i+1<argc)parameters.nutrient_regen_period=uint16_t(std::clamp<uint64_t>(number(argv[++i],parameters.nutrient_regen_period),1,UINT16_MAX));
    else if(a=="--metabolism-period"&&i+1<argc)parameters.base_metabolism_period=uint16_t(std::clamp<uint64_t>(number(argv[++i],parameters.base_metabolism_period),1,UINT16_MAX));
    else if(a=="--birth-cost"&&i+1<argc)parameters.birth_energy_cost=uint16_t(std::clamp<uint64_t>(number(argv[++i],parameters.birth_energy_cost),1,UINT16_MAX));
    else if(a=="--wall-build-cost"&&i+1<argc)parameters.wall_build_cost=uint16_t(std::clamp<uint64_t>(number(argv[++i],parameters.wall_build_cost),1,UINT16_MAX));
    else if(a=="--battery-build-cost"&&i+1<argc)parameters.battery_build_cost=uint16_t(std::clamp<uint64_t>(number(argv[++i],parameters.battery_build_cost),1,UINT16_MAX));
    else if(a=="--generator-build-cost"&&i+1<argc)parameters.generator_build_cost=uint16_t(std::clamp<uint64_t>(number(argv[++i],parameters.generator_build_cost),1,UINT16_MAX));
    else if(a=="--generator-output"&&i+1<argc)parameters.generator_output_per_tick=uint16_t(std::clamp<uint64_t>(number(argv[++i],parameters.generator_output_per_tick),0,UINT16_MAX));
    else if(a=="--generator-contribution"&&i+1<argc)parameters.generator_contribution=uint16_t(std::clamp<uint64_t>(number(argv[++i],parameters.generator_contribution),1,UINT16_MAX));
    else if(a=="--build-cooldown"&&i+1<argc)parameters.build_cooldown_ticks=uint16_t(std::clamp<uint64_t>(number(argv[++i],parameters.build_cooldown_ticks),1,UINT16_MAX));
    else if(a=="--birth-cooldown"&&i+1<argc)parameters.birth_cooldown_ticks=uint16_t(std::clamp<uint64_t>(number(argv[++i],parameters.birth_cooldown_ticks),1,UINT16_MAX));
    else if(a=="--transfer-rate"&&i+1<argc)parameters.transfer_rate=uint16_t(std::clamp<uint64_t>(number(argv[++i],parameters.transfer_rate),1,UINT16_MAX));
    else if(a=="--size"&&i+1<argc){size_set=true;std::string_view v(argv[++i]);size_t x=v.find('x');if(x!=v.npos){w=uint16_t(number(v.substr(0,x),w));h=uint16_t(number(v.substr(x+1),h));}}
    else if(a=="--agents"&&i+1<argc){agents_set=true;agents=uint32_t(number(argv[++i],agents));}else if(a=="--seed"&&i+1<argc)seed=number(argv[++i],seed);else if(a=="--weight-seed"&&i+1<argc){weight_seed_set=true;weight_seed=number(argv[++i],0);}else if(a.size()&&a[0]!='-')seed=number(a,seed);
  }
  if(cli){batch=false;gui=false;web=false;}
  if(sweep){if(!agents_set)agents=64;if(!size_set){w=64;h=64;}ticks=ticks?ticks:4000;trials=std::max(1u,trials);top=std::clamp<size_t>(top,1,32);return run_sweep(seed,agents,w,h,ticks,trials,top)?0:2;}
  sim::World world;world.parameters=parameters;if(weight_seed_set)world.weight_seed=weight_seed;try{world.initialize(seed,agents,w,h);}catch(const std::exception& e){std::cerr<<"configuration error: "<<e.what()<<'\n';return 2;}
  sim::ModLoader mods;if(!neat)mods.skip_id("sim.neat_brain");std::string mod_error;
#ifdef SIMPLAT_MOD_LIB_DIR
  mods.add_library_path(SIMPLAT_MOD_LIB_DIR);
#endif
#ifdef SIMPLAT_MOD_DIR
  if(!mods.load_directory(SIMPLAT_MOD_DIR,world,mod_error))std::cerr<<"mod loader: "<<mod_error<<'\n';
#endif
  for(const auto& diagnostic:mods.diagnostics())std::cerr<<"mod note: "<<diagnostic<<'\n';
  if(batch){if(!ticks)ticks=1000;world.step(ticks);sim::render_status(world,std::cout);if(story)sim::render_story(world,std::cout,story_years);if(neat)world.log_mods(std::cout);return 0;}if(web)return sim::run_web(world,web_port);if(gui){sim::run_view(world);return 0;}
  std::cout<<"simplat swarm seed="<<seed<<" agents="<<agents<<" world="<<w<<'x'<<h<<" commands: help, step/run, inspect, story, neat, tui/gui, web, quit\n";
  std::string line;while(std::cout<<"> "&&std::getline(std::cin,line)){
    if(line=="quit"||line=="q")break;
    if(line=="help")std::cout<<"step [N] | run [N] | status | map | log [N] | story [N] | inspect ID | neat | tui/gui | web | save PATH | load PATH | quit\n";
    else if(line=="status")sim::render_status(world,std::cout);else if(line=="map")sim::render_map(world,std::cout);
    else if(line.rfind("step",0)==0||line.rfind("run",0)==0){size_t p=line.find(' ');const uint32_t n=uint32_t(p==line.npos?1:number(std::string_view(line).substr(p+1),1));world.step(n);sim::render_status(world,std::cout);}
    else if(line=="log"||line.rfind("log ",0)==0){size_t p=line.find(' ');const size_t n=p==line.npos?20:size_t(number(std::string_view(line).substr(p+1),20));sim::render_chronicle(world,std::cout,n);}
    else if(line=="story"||line.rfind("story ",0)==0){size_t p=line.find(' ');sim::render_story(world,std::cout,p==line.npos?10:size_t(number(std::string_view(line).substr(p+1),10)));}
    else if(line=="inspect"||line.rfind("inspect ",0)==0){std::istringstream input(line);std::string command,id_text,extra;uint64_t id{};if((input>>command>>id_text)&&!(input>>extra)){const auto parsed=std::from_chars(id_text.data(),id_text.data()+id_text.size(),id);if(parsed.ec!=std::errc{}||parsed.ptr!=id_text.data()+id_text.size())std::cout<<"usage: inspect ID\n";else if(id>=world.agent_capacity())sim::inspect_agent(world,sim::invalid_id,std::cout);else sim::inspect_agent(world,sim::Id(id),std::cout);}else std::cout<<"usage: inspect ID\n";}
    else if(line=="neat")world.log_mods(std::cout);
    else if(line=="gui"||line=="tui"||line=="view"){sim::run_view(world);std::cout<<"Returned to CLI at tick "<<world.tick<<'\n';}
    else if(line=="web"){const int result=sim::run_web(world,web_port);std::cout<<"Returned to CLI at tick "<<world.tick<<" (web exit "<<result<<")\n";}
    else if(line.rfind("save ",0)==0){std::string error;if(world.save(std::string(line.substr(5)),error))std::cout<<"saved\n";else std::cout<<"error: "<<error<<'\n';}
    else if(line.rfind("load ",0)==0){std::string error;if(world.load(std::string(line.substr(5)),error))std::cout<<"loaded\n";else std::cout<<"error: "<<error<<'\n';}
    else if(!line.empty())std::cout<<"unknown command; type help\n";
  }
}
