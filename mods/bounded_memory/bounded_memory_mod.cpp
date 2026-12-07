#include "sim/engine.hpp"
#include <algorithm>
#include <array>
#include <istream>
#include <ostream>

namespace sim {
// Validation mod: fixed-capacity per-agent memory, deterministic replacement, and
// imperfect transfer. Kept in its own source file and uses only the public Mod API.
class BoundedMemoryMod final : public Mod {
    static constexpr size_t slots=4;
    struct Fact { Id place{invalid_id}; uint32_t confidence{}; };
    std::vector<std::array<Fact,slots>> memory_;
public:
    std::string_view name() const noexcept override { return "bounded_memory"; }
    void on_register(ModRegistrar& registrar) override {
        registrar.add_component("sim.bounded_memory.slots");
        registrar.add_action("sim.bounded_memory.share_rumor",[this](World& world,uint32_t sender,uint32_t receiver,int32_t) {
            if(sender>=memory_.size()||receiver>=memory_.size()||sender==receiver)return;
            const Fact* known=nullptr;
            for(const auto& fact:memory_[sender])if(fact.place!=invalid_id&&fact.confidence&&(!known||fact.confidence>known->confidence))known=&fact;
            if(!known)return;
            const Fact rumor=*known; auto& destination=memory_[receiver]; size_t slot=slots;
            for(size_t k=0;k<slots;++k)if(destination[k].place==rumor.place){slot=k;break;}
            if(slot==slots)for(size_t k=0;k<slots;++k)if(destination[k].place==invalid_id){slot=k;break;}
            if(slot==slots)slot=(sender+receiver)%slots;
            destination[slot]={rumor.place,std::max<uint32_t>(1,rumor.confidence*3/4)};
            const auto& a=world.agents[sender]; world.record({world.tick,uint16_t(EventType::MemoryTransfer),sender,rumor.place,int32_t(receiver),a.location,a.x,a.y,0,0});
        });
    }
    void on_attach(World& world,uint32_t count) override { memory_.reserve(world.agent_capacity()); memory_.resize(count); }
    bool known_resource(uint32_t agent,uint32_t current,uint32_t& location,uint8_t& confidence) const override {
        if(agent>=memory_.size()) return false;
        const Fact* best=nullptr;
        for(const auto& fact:memory_[agent]) if(fact.place!=invalid_id&&fact.place!=current&&fact.confidence&&(!best||fact.confidence>best->confidence))best=&fact;
        if(!best)return false; location=best->place; confidence=uint8_t(std::min<uint32_t>(100,best->confidence)); return true;
    }
    void inspect_agent(const World& world,uint32_t agent,std::ostream& out) const override {
        if(agent>=memory_.size()||agent>=world.agents.size()||!world.agents[agent].active) { out<<"no memory state"; return; }
        out<<"slots=";
        bool first=true;
        for(const auto& fact:memory_[agent]) if(fact.place!=invalid_id) { if(!first)out<<", "; first=false; out<<location_name(world.seed,fact.place)<<':'<<fact.confidence; }
        if(first)out<<"empty";
    }
    uint64_t state_hash() const noexcept override {
        uint64_t h=0x6d656d6f72795f31ULL;
        for(const auto& row:memory_)for(const auto& fact:row)h=mix64(h^(uint64_t(fact.place)<<32)^fact.confidence);
        return h;
    }
    void save_state(std::ostream& out) const override {
        out << memory_.size() << '\n';
        for(const auto& row:memory_) for(const auto& fact:row) out<<fact.place<<' '<<fact.confidence<<'\n';
    }
    bool load_state(std::istream& in) override {
        size_t n{}; if(!(in>>n) || n>10000000) return false;
        std::vector<std::array<Fact,slots>> next(n);
        for(auto& row:next) for(auto& fact:row) if(!(in>>fact.place>>fact.confidence)) return false;
        memory_=std::move(next); return true;
    }
    void on_birth(World& w,uint32_t child,uint32_t parent_a,uint32_t parent_b) override {
        if(child>=memory_.size()) memory_.resize(size_t(child)+1);
        auto& dst=memory_[child];
        const uint64_t h=mix64(w.seed^(uint64_t(child)<<32)^w.tick);
        const uint32_t parents[2]={parent_a,parent_b};
        for(size_t p=0;p<2;++p) if(parents[p]<memory_.size()) {
            const auto& src=memory_[parents[p]];
            const Fact fact=src[(h+p)%slots];
            if(fact.place!=invalid_id&&fact.confidence) dst[p]={fact.place,std::max<uint32_t>(1,fact.confidence*(65U+uint32_t((h>>(p*8))%16))/100U)};
        }
    }
    void on_death(World&,uint32_t agent) override { if(agent<memory_.size()) memory_[agent]={}; }
    void on_tick(World& w, uint64_t tick) override {
        for(Id i:w.active_agent_ids()) {
            auto& m=memory_[i]; auto& a=w.agents[i];
            size_t slot=0; for(size_t k=0;k<slots;++k) if(m[k].place==a.location){slot=k;goto found;}
            for(size_t k=0;k<slots;++k) if(m[k].place==invalid_id){slot=k;goto found;}
            slot=size_t((tick+i)%slots); // bounded deterministic forgetting policy
            found:
            m[slot]={a.location,100};
            // Sparse contact exchange transfers one uncertain remembered location.
            if(((tick+i)%97)==0 && w.living_count()>1) {
                Id peer=w.active_agent_ids()[(size_t(i)+1+size_t(tick%w.living_count()))%w.living_count()]; if(peer==i) continue;
                // If this agent carries an active faction message, prefer a known social
                // contact who has not heard it yet; each transfer still competes for memory.
                if(a.faction<w.factions.size()&&w.factions[a.faction].active&&a.decree_belief==w.factions[a.faction].decree&&a.decree_belief)for(const auto& relation:a.relations)if(relation.peer<w.agents.size()&&w.agents[relation.peer].active&&w.agents[relation.peer].faction==a.faction&&w.agents[relation.peer].decree_belief!=a.decree_belief){peer=relation.peer;break;}
                const auto& pm=memory_[peer]; const Fact fact=pm[(tick+i)%slots];
                if(fact.place!=invalid_id && fact.confidence>0 && a.traits.trust>15) {
                    Id rumor=fact.place;
                    if((tick+i)%(12U-a.core.intellect/12U)==0) rumor=Id((fact.place+1+(tick+i)%3)%w.locations.size()); // occasional confident but inaccurate rumor
                    size_t dst=slots;
                    for(size_t k=0;k<slots;++k)if(m[k].place==rumor){dst=k;break;}
                    if(dst==slots)dst=size_t((tick+i+1)%slots);
                    m[dst]={rumor,std::max<uint32_t>(1,fact.confidence*(55U+a.core.intellect/4U)/100U)};
                    w.record({tick,uint16_t(EventType::MemoryTransfer),i,rumor,int32_t(peer),a.location,a.x,a.y,0,0});
                    // A location rumor can carry a faction's current decree too; low trust and
                    // limited slots make the message lossy and keep ideology subjective.
                    Agent& listener=w.agents[peer];
                    if(a.faction==listener.faction&&a.faction<w.factions.size()&&w.factions[a.faction].active&&a.decree_belief==w.factions[a.faction].decree&&a.decree_belief&&listener.decree_belief!=a.decree_belief&&a.traits.trust>35) {
                        listener.decree_belief=a.decree_belief;listener.decree_trust=uint8_t(std::min(100U,unsigned(a.decree_trust)*fact.confidence/100U));
                        w.record({tick,uint16_t(EventType::Propaganda),i,peer,int32_t(listener.decree_belief),a.faction,listener.x,listener.y,0,0});
                    }
                }
            }
        }
    }
};
}

extern "C" sim::Mod* sim_create_mod_v1() { return new sim::BoundedMemoryMod(); }
extern "C" void sim_destroy_mod_v1(sim::Mod* mod) { delete mod; }
