#include "sim/engine.hpp"
#include "sim/render.hpp"
#include "sim/view.hpp"
#include "sim/mod_loader.hpp"
#include <charconv>
#include <algorithm>
#include <chrono>
#include <iostream>
#include <random>
#include <sstream>
#include <string_view>
static uint64_t number(const char* s, uint64_t fallback) { uint64_t n{}; auto r=std::from_chars(s,s+std::char_traits<char>::length(s),n); return r.ec==std::errc{}?n:fallback; }
int main(int argc,char**argv) {
    sim::World world; uint64_t seed=1; uint32_t agents=1000; uint16_t width=sim::map_width,height=sim::map_height;
    bool cli=false,batch=false,neat=false; uint64_t batch_ticks=1000; bool have_seed=false,have_agents=false,have_width=false,have_height=false;
    std::random_device random_source;
    for(int i=1;i<argc;++i){std::string_view arg(argv[i]);
        if(arg=="--cli")cli=true; else if(arg=="--neat")neat=true; else if(arg=="--batch"){batch=true;if(i+1<argc&&argv[i+1][0]!='-')batch_ticks=number(argv[++i],1000);}
        else if(arg=="--size"&&i+1<argc){std::string_view size(argv[++i]);auto x=size.find('x');if(x!=size.npos){const uint64_t w=number(std::string(size.substr(0,x)).c_str(),0),h=number(std::string(size.substr(x+1)).c_str(),0);if(w>UINT16_MAX||h>UINT16_MAX){std::cerr<<"world dimensions must be at most 65535 per axis\n";return 2;}width=uint16_t(w);height=uint16_t(h);have_width=have_height=true;}}
        else if(!arg.empty()&&arg[0]!='-'){if(!have_seed&&(arg=="rand"||arg=="random")){const uint64_t clock=uint64_t(std::chrono::high_resolution_clock::now().time_since_epoch().count());seed=(uint64_t(random_source())<<32)^random_source()^clock;have_seed=true;}else{const uint64_t n=number(argv[i],UINT64_MAX);if(n!=UINT64_MAX){if(!have_seed){seed=n;have_seed=true;}else if(!have_agents){if(n>UINT32_MAX){std::cerr<<"agent count exceeds uint32 range\n";return 2;}agents=uint32_t(n);have_agents=true;}else if(!have_width){if(n>UINT16_MAX){std::cerr<<"world dimensions must be at most 65535 per axis\n";return 2;}width=uint16_t(n);have_width=true;}else if(!have_height){if(n>UINT16_MAX){std::cerr<<"world dimensions must be at most 65535 per axis\n";return 2;}height=uint16_t(n);have_height=true;}}}}
    }
    try{world.initialize(seed,agents,width,height);}catch(const std::exception&e){std::cerr<<"world configuration: "<<e.what()<<'\n';return 2;}
    // F8: opt-in mod-supplied intents. Without this flag no intent mod drives
    // agent decisions and the macro simulation is byte-identical to F7.
    if(neat)world.enable_mod_intents(true);
    sim::ModLoader mods;
    // The NEAT brain is an opt-in experiment: keep it out of the default load
    // order (and default state hash / macro goldens) unless --neat was passed.
    if(!neat) mods.skip_id("sim.neat_brain");
#ifdef SIMPLAT_MOD_LIB_DIR
    mods.add_library_path(SIMPLAT_MOD_LIB_DIR);
#endif
    std::string mod_error;
    if(!mods.load_directory(SIMPLAT_MOD_DIR,world,mod_error)) std::cerr<<"mod loader: "<<mod_error<<" (continuing without mods)\n";
    for(const auto& diagnostic:mods.diagnostics())std::cerr<<"mod note: "<<diagnostic<<'\n';
    if(batch) { world.step(uint32_t(batch_ticks)); sim::render_status(world,std::cout); sim::render_map(world,std::cout); return 0; }
    if(!cli) { sim::run_view(world); return 0; }
    std::cout<<"SimPlat ASCII | seed="<<seed<<" agents="<<agents<<" world="<<world.width<<"x"<<world.height<<" | help for commands\n";
    std::string line;
    while(std::cout<<"> " && std::getline(std::cin,line)) {
        if(line=="quit"||line=="q") break;
        if(line=="help") std::cout<<"step [N] | run [N] | status | map | gui/view | who <location|id> <tick|year:N|range> | log [N] [filter] | story [years] | inspect ID | factions | mods | action ACTION_ID ACTOR_ID TARGET_ID | save PATH | load PATH | quit\nViewer: WASD/arrows pan, mouse drag pan, wheel/+/- zoom, Tab next settlement, Home center, Space pause, N tick, Q quit. Hover details are on the bottom line.\nwho clamps ranges that extend past the current tick and prints a note; `mods` lists discovered/loaded mods plus components, actions, and errors. Start with --neat to let an intent mod (mods/neat_brain) drive agent decisions.\n";
        else if(line=="step" || line.rfind("step ",0)==0) { uint32_t n=line.size()>5?uint32_t(number(line.c_str()+5,1)):1; world.step(n); sim::render_status(world,std::cout); }
        else if(line=="run"||line.rfind("run ",0)==0) { world.step(uint32_t(line.size()>4?number(line.c_str()+4,100):100)); sim::render_status(world,std::cout); }
        else if(line=="status") sim::render_status(world,std::cout);
        else if(line=="map") sim::render_map(world,std::cout);
        else if(line=="gui"||line=="view"){sim::run_view(world);std::cout<<"Returned to CLI at tick "<<world.tick<<"\n";}
        else if(line.rfind("who ",0)==0||line.rfind("presence ",0)==0){const size_t prefix=line[0]=='w'?4:9;std::string args=line.substr(prefix);const size_t split=args.find_last_of(" \t");if(split==std::string::npos){std::cout<<"error: usage: who <location name or id> <tick|year:N|start-end>\n";}else{std::string place=args.substr(0,split),clock=args.substr(split+1);while(!place.empty()&&place.back()==' ')place.pop_back();sim::Id location=sim::invalid_id;const uint64_t numeric=number(place.c_str(),UINT64_MAX);if(numeric!=UINT64_MAX&&numeric<world.locations.size())location=sim::Id(numeric);else for(sim::Id i=0;i<world.locations.size();++i)if(sim::location_name(world.seed,i)==place){location=i;break;}
            auto parse_u64=[](std::string_view text,uint64_t& value){if(text.empty())return false;auto r=std::from_chars(text.data(),text.data()+text.size(),value);return r.ec==std::errc{}&&r.ptr==text.data()+text.size();};
            uint64_t first=0,last=0;bool valid=true;
            if(clock.rfind("year:",0)==0){std::string_view years(clock.data()+5,clock.size()-5);const size_t dash=years.find('-');uint64_t y0=0,y1=0;if(dash==std::string_view::npos){valid=parse_u64(years,y0);y1=y0;}else{valid=parse_u64(years.substr(0,dash),y0)&&parse_u64(years.substr(dash+1),y1);}valid=valid&&y0>0&&y1>=y0;first=(y0-1)*360;last=y1*360-1;}
            else{const size_t dash=clock.find('-');if(dash==std::string::npos)valid=parse_u64(clock,first),last=first;else valid=parse_u64(std::string_view(clock).substr(0,dash),first)&&parse_u64(std::string_view(clock).substr(dash+1),last);}
            if(location==sim::invalid_id)std::cout<<"error: unknown location\n";else if(!valid)std::cout<<"error: invalid time; use tick, A-B, or year:N / year:N-M\n";else world.query_presence(location,first,last,std::cout);}
        }
        else if(line=="factions") sim::render_factions(world,std::cout);
        else if(line=="mods") {
            std::cout<<"MODS  loaded="<<mods.load_order().size()<<"  discovered="<<mods.mods().size()<<"\n";
            for(const auto& info:mods.mods()) {
                if(info.loaded)std::cout<<"  loaded   "<<info.id<<" v"<<info.version<<" api="<<info.api_version<<(info.library.empty()?"":" library="+info.library)<<'\n';
                else if(!info.error.empty())std::cout<<"  error    "<<(info.id.empty()?info.source:info.id)<<": "<<info.error<<'\n';
            }
            for(const auto& id:world.registered_components())std::cout<<"  component "<<id<<'\n';
            for(size_t i=0;i<world.registered_actions().size();++i)std::cout<<"  action    "<<i<<" "<<world.registered_actions()[i]<<'\n';
            if(mods.load_order().empty())std::cout<<"  no mods loaded\n";
            for(const auto& diagnostic:mods.diagnostics())std::cout<<"  note     "<<diagnostic<<'\n';
            for(const auto& error:world.mod_errors())std::cout<<"  runtime  "<<error<<'\n';
        }
        else if(line.rfind("action ",0)==0) { std::istringstream args(line.substr(7)); sim::Id action,actor,target; if(!(args>>action>>actor>>target))std::cout<<"error: usage: action ACTION_ID ACTOR_ID TARGET_ID\n"; else if(world.execute_action(action,actor,target))std::cout<<"action executed\n"; else std::cout<<"error: action failed or ID is invalid\n"; }
        else if(line=="log"||line.rfind("log ",0)==0) { std::istringstream args(line.size()>3?line.substr(3):""); size_t limit=20; std::string filter; args>>limit>>filter; sim::render_chronicle(world,std::cout,limit,filter); }
        else if(line=="story"||line.rfind("story ",0)==0) sim::render_story(world,std::cout,line.size()>5?size_t(number(line.c_str()+6,20)):20);
        else if(line.rfind("inspect ",0)==0) sim::inspect_agent(world,sim::Id(number(line.c_str()+8,sim::invalid_id)),std::cout);
        else if(line.rfind("save ",0)==0) { std::string e; if(world.save(line.substr(5),e))std::cout<<"saved\n";else std::cout<<"error: "<<e<<'\n'; }
        else if(line.rfind("load ",0)==0) { std::string e; if(world.load(line.substr(5),e))std::cout<<"loaded\n";else std::cout<<"error: "<<e<<'\n'; }
        else if(!line.empty()) std::cout<<"error: unknown command; type help\n";
    }
}
