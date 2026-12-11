#include "sim/engine.hpp"
#include "sim/mod_loader.hpp"
#include "sim/render.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <sstream>

namespace {
class TestMod final:public sim::Mod {
public:
    explicit TestMod(std::string id):id_(std::move(id)){}
    std::string_view name() const noexcept override{return id_;}
    void on_tick(sim::World&,uint64_t) override{}
private: std::string id_;
};
class FailingMod final:public sim::Mod {
public:
    std::string_view name() const noexcept override{return "test.failure";}
    void on_tick(sim::World&,uint64_t) override{throw std::runtime_error("intentional test fault");}
};
bool load_native_mods(sim::ModLoader& loader,sim::World& world,std::string& error) {
    loader.add_library_path(SIMPLAT_MOD_LIB_DIR);
    return loader.load_directory(SIMPLAT_MOD_DIR,world,error);
}
}

int main() {
    std::string error;
    sim::ModLoader loader_a,loader_b;
    sim::World a,b;
    a.initialize(42,1000); b.initialize(42,1000);
    if(!load_native_mods(loader_a,a,error)||!load_native_mods(loader_b,b,error)){std::cerr<<error<<'\n';return 1;}
    if(loader_a.load_order().size()!=3||loader_a.load_order()[0]!="sim.bounded_memory"||loader_a.load_order()[1]!="sim.settlement_watcher"||loader_a.load_order()[2]!="sim.neat_brain")return 12;
    a.step(500); b.step(500);
    if(a.state_hash()!=b.state_hash())return 1;
    uint64_t energy=0; for(sim::Id id:a.active_agent_ids())energy+=uint64_t(std::max(0,a.agents[id].energy));
    if(energy/a.living_count()<40)return 2;
    if(a.factions.empty())return 3;
    if(!a.execute_action(0,0,1)||!b.execute_action(0,0,1)||a.state_hash()!=b.state_hash())return 4;
    bool faction_story=false,rumor=false;
    for(size_t i=0;i<a.chronicle.size();++i) { const auto&e=a.chronicle.at(i); faction_story|=e.type==uint16_t(sim::EventType::FactionFormed)||e.type==uint16_t(sim::EventType::FactionJoined)||e.type==uint16_t(sim::EventType::LeaderChanged); rumor|=e.type==uint16_t(sim::EventType::MemoryTransfer); }
    if(!faction_story||!rumor)return 5;

    std::ostringstream log,inspection;
    sim::render_chronicle(a,log,20);
    sim::inspect_agent(a,0,inspection);
    if(log.str().find(" gathers ")==std::string::npos&&log.str().find(" walks ")==std::string::npos&&log.str().find("shares a rumor")==std::string::npos)return 6;
    if(inspection.str().find("traits:")==std::string::npos||inspection.str().find("bounded_memory:")==std::string::npos)return 7;

    const auto path=std::filesystem::temp_directory_path()/"simplat-smoke.snapshot";
    if(!a.save(path,error))return 8;
    sim::ModLoader restore_loader;
    sim::World restored; restored.initialize(1,1);
    if(!load_native_mods(restore_loader,restored,error)){std::cerr<<error<<'\n';return 9;}
    if(!restored.load(path,error)){std::cerr<<error<<'\n';return 9;}
    if(restored.state_hash()!=a.state_hash())return 10;
    std::filesystem::remove(path);

    sim::ModLoader manifest_loader;
    sim::World from_manifest; from_manifest.initialize(8,4);
    if(!load_native_mods(manifest_loader,from_manifest,error))return 11;
    if(manifest_loader.load_order().size()!=3||manifest_loader.load_order()[0]!="sim.bounded_memory"||manifest_loader.load_order()[1]!="sim.settlement_watcher"||manifest_loader.load_order()[2]!="sim.neat_brain")return 12;
    if(from_manifest.registered_components().empty()||from_manifest.registered_actions().empty())return 13;

    const auto mod_dir=std::filesystem::temp_directory_path()/"simplat-mod-order";
    std::filesystem::remove_all(mod_dir); std::filesystem::create_directories(mod_dir);
    { std::ofstream(mod_dir/"z.toml")<<"id = \"z.mod\"\nversion = \"1.0\"\napi_version = 1\nfactory = \"z\"\ndependencies = [\"a.mod\"]\n";
      std::ofstream(mod_dir/"a.toml")<<"id = \"a.mod\"\nversion = \"1.0\"\napi_version = 1\nfactory = \"a\"\ndependencies = []\n"; }
    sim::ModLoader ordered; ordered.register_factory("a",[]{return std::make_unique<TestMod>("a.mod");}); ordered.register_factory("z",[]{return std::make_unique<TestMod>("z.mod");});
    sim::World order_world; order_world.initialize(1,1);
    if(!ordered.load_directory(mod_dir,order_world,error)||ordered.load_order().size()!=2||ordered.load_order()[0]!="a.mod"||ordered.load_order()[1]!="z.mod")return 14;
    std::filesystem::remove_all(mod_dir);

    // A malformed manifest is reported but must not take down the loader.
    const auto broken_dir=std::filesystem::temp_directory_path()/"simplat-mod-broken";
    std::filesystem::remove_all(broken_dir); std::filesystem::create_directories(broken_dir);
    { std::ofstream(broken_dir/"mod.toml")<<"id = \"broken.mod\"\nversion = \"1.0\"\napi_version = 1\nlibrary = \"missing_library\"\n"; }
    sim::ModLoader broken; sim::World broken_world; broken_world.initialize(1,1);
    if(!broken.load_directory(broken_dir,broken_world,error))return 21;
    if(broken.mods().size()!=1||broken.mods()[0].loaded||broken.mods()[0].error.empty())return 22;
    std::filesystem::remove_all(broken_dir);

    sim::World isolated; isolated.initialize(3,8); FailingMod failure; isolated.add_mod(failure); isolated.step(2);
    if(isolated.mod_errors().size()!=1)return 15;
    bool disabled_event=false; for(size_t i=0;i<isolated.chronicle.size();++i)disabled_event|=isolated.chronicle.at(i).type==uint16_t(sim::EventType::ModError);
    if(!disabled_event)return 16;

    sim::ModLoader life_loader;
    sim::World life; life.initialize(42,1000);
    if(!load_native_mods(life_loader,life,error))return 18;
    life.step(1200);
    bool raided=false,traded=false,crafted=false; for(size_t i=0;i<life.chronicle.size();++i){const auto&e=life.chronicle.at(i);raided|=e.type==uint16_t(sim::EventType::FactionAttack);traded|=e.type==uint16_t(sim::EventType::Trade);crafted|=e.type==uint16_t(sim::EventType::Craft);}
    if(life.agents.size()<=1000||!raided||!traded||!crafted||life.living_count()==1000)return 18;
    std::ostringstream story,faction_log; sim::render_story(life,story,20); sim::render_chronicle(life,faction_log,20,"faction"); if(story.str().find("crisis")==std::string::npos||faction_log.str().find("crisis")==std::string::npos)return 19;
    sim::World mortality; mortality.initialize(99,2); mortality.agents[0].age=89; mortality.tick=360; mortality.step(); bool old_age_death=false; for(size_t i=0;i<mortality.chronicle.size();++i)old_age_death|=mortality.chronicle.at(i).type==uint16_t(sim::EventType::Death); if(!old_age_death)return 20;

    sim::EventLog ring;
    for(size_t i=0;i<sim::EventLog::capacity+3;++i)ring.push({i,1,0,0,0});
    if(ring.size()!=sim::EventLog::capacity||ring.dropped()!=3||ring.at(0).tick!=3)return 17;
    return 0;
}
