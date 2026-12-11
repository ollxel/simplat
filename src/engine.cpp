#include "sim/engine.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <sstream>

namespace sim {
uint64_t mix64(uint64_t x) noexcept {
    x += 0x9e3779b97f4a7c15ULL; x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL; return x ^ (x >> 31);
}
uint64_t rng_stream_seed(uint64_t seed,RngStreamId stream) noexcept {
    // WorldMacro is the legacy identity: macro terrain, region resources, agent
    // seeds, and social rolls all keep their pre-refactor derivations. WorldMicro
    // is a separate stream so the new sub-grid can never shift existing output.
    switch(stream) {
        case RngStreamId::WorldMacro: return seed;
        case RngStreamId::WorldMicro: return mix64(seed^0x6d6963726f2d7374ULL);
        case RngStreamId::Agent: return mix64(seed^0x6167656e742d7374ULL);
        default: return mix64(seed^(uint64_t(stream)*0x9e3779b97f4a7c15ULL));
    }
}
EventLog::EventLog():events_(std::make_unique<Event[]>(capacity)){}
void EventLog::push(const Event& e) noexcept {
    if(size_<capacity) { events_[(begin_+size_)%capacity]=e; ++size_; }
    else { events_[begin_]=e; begin_=(begin_+1)%capacity; ++dropped_; }
}
const Event& EventLog::at(size_t i) const noexcept { return events_[(begin_+i)%capacity]; }
size_t EventLog::first_at_or_after(uint64_t tick) const noexcept {
    size_t lo=0,hi=size_;
    while(lo<hi){const size_t mid=(lo+hi)/2;if(at(mid).tick<tick)lo=mid+1;else hi=mid;}
    return lo;
}
void EventLog::restore(const Event* e,size_t n,uint64_t d) noexcept {
    begin_=0; size_=std::min(n,capacity); dropped_=d;
    for(size_t i=0;i<size_;++i) events_[i]=e[i];
}

namespace {
constexpr std::array<const char*,12> first_syllables={"Ari","Bel","Cor","Dara","Eli","Fen","Galen","Hali","Ira","Jori","Kell","Luma"};
constexpr std::array<const char*,12> last_syllables={"an","en","is","or","a","in","os","eth","ia","un","el","ar"};
constexpr std::array<const char*,12> family_syllables={"Ash","Bright","Copper","Dusk","Elder","Frost","Green","High","Iron","Juniper","Kindle","Long"};
constexpr std::array<const char*,12> place_ends={"ford","mere","hold","watch","stead","cross","field","reach","fall","wick","haven","ridge"};
uint32_t lattice(uint64_t seed,int x,int y,uint64_t salt) noexcept {return uint32_t(mix64(seed^salt^(uint64_t(uint32_t(x))*0x9e3779b97f4a7c15ULL)^(uint64_t(uint32_t(y))*0xbf58476d1ce4e5b9ULL))&0xffffU);}
uint32_t smooth_weight(uint32_t t) noexcept {const uint64_t q=t;return uint32_t((q*q*(3ULL*65535-2*q))/(65535ULL*65535));}
uint32_t noise2(uint64_t seed,int x,int y,int scale,uint64_t salt) noexcept {
    const int gx=x/scale,gy=y/scale;const uint32_t fx=smooth_weight(uint32_t((x%scale)*65535/scale)),fy=smooth_weight(uint32_t((y%scale)*65535/scale));
    auto lerp=[](uint32_t a,uint32_t b,uint32_t t){return uint32_t((uint64_t(a)*(65535-t)+uint64_t(b)*t)/65535);};
    return lerp(lerp(lattice(seed,gx,gy,salt),lattice(seed,gx+1,gy,salt),fx),lerp(lattice(seed,gx,gy+1,salt),lattice(seed,gx+1,gy+1,salt),fx),fy);
}
uint32_t noise1(uint64_t seed,int x,int scale,uint64_t salt) noexcept {
    const int gx=x/scale;const uint32_t t=smooth_weight(uint32_t((x%scale)*65535/scale));
    const uint32_t a=uint32_t(mix64(seed^salt^uint64_t(gx)*0x9e3779b97f4a7c15ULL)&0xffffU),b=uint32_t(mix64(seed^salt^uint64_t(gx+1)*0x9e3779b97f4a7c15ULL)&0xffffU);
    return uint32_t((uint64_t(a)*(65535-t)+uint64_t(b)*t)/65535);
}
uint32_t fbm(uint64_t seed,int x,int y,uint64_t salt) noexcept {
    return (noise2(seed,x,y,72,salt)*4U+noise2(seed,x,y,36,salt+1)*3U+noise2(seed,x,y,18,salt+2)*2U+noise2(seed,x,y,9,salt+3))/10U;
}


class WorldRegistrar final : public ModRegistrar {
public:
    WorldRegistrar(World& world,std::vector<std::string>& components,std::vector<std::string>& actions,std::vector<ActionCallback>& callbacks,std::vector<size_t>& owners,size_t owner)
        :world_(world),components_(components),actions_(actions),callbacks_(callbacks),owners_(owners),owner_(owner){}
    bool add_component(std::string_view id) override { return add(components_,id); }
    bool add_action(std::string_view id,ActionCallback callback) override {
        if(!add(actions_,id))return false;
        callbacks_.push_back(std::move(callback)); owners_.push_back(owner_); return true;
    }
    bool register_block_type(std::string_view id,uint8_t hardness,uint8_t required_tool_tier,uint32_t material_tag) override {
        return world_.register_block_type(id,hardness,required_tool_tier,material_tag);
    }
    bool register_tool(std::string_view id,uint8_t tier,uint8_t min_quality) override {
        return world_.register_tool(id,tier,min_quality);
    }
    bool add_policy(std::string_view id,PolicyCallback callback) override {
        return world_.register_policy(id,std::move(callback));
    }
private:
    static bool add(std::vector<std::string>& list,std::string_view id) {
        if(id.empty()||std::find(list.begin(),list.end(),id)!=list.end()) return false;
        list.emplace_back(id); return true;
    }
    World& world_;
    std::vector<std::string>& components_; std::vector<std::string>& actions_;
    std::vector<ActionCallback>& callbacks_; std::vector<size_t>& owners_; size_t owner_;
};


struct Recipe { ItemKind output; std::array<uint8_t,resource_kind_count> inputs; uint8_t attribute; uint8_t threshold; uint8_t batch; };
constexpr std::array<Recipe,item_kind_count> recipes={{
    {ItemKind::Tool,{0,2,3,0},2,28,1}, {ItemKind::Weapon,{0,4,1,0},2,35,1},
    {ItemKind::Armor,{0,3,3,0},2,30,1}, {ItemKind::Medicine,{1,0,0,3},1,30,1},
    {ItemKind::Ration,{6,0,1,0},1,20,1}
}};
bool craft_agent(World& world,Id id,uint32_t roll) noexcept {
    Agent& a=world.agents[id];
    for(const Recipe& recipe:recipes) {
        const size_t item=size_t(recipe.output);
        bool wanted=false;
        switch(recipe.output) {
            case ItemKind::Tool: wanted=a.items[item]<2; break;
            case ItemKind::Weapon: wanted=a.items[item]<(a.traits.cruelty>55?2:1)&&(a.traits.cruelty>48||a.traits.greed>72||a.faction!=invalid_id); break;
            case ItemKind::Armor: wanted=a.items[item]<1&&(a.faction!=invalid_id||a.wounds>0||a.traits.loyalty>72); break;
            case ItemKind::Medicine: wanted=a.items[item]<3&&(a.wounds>=2||a.energy<58); break;
            case ItemKind::Ration: wanted=a.items[item]<5&&a.inventory[size_t(ResourceKind::Food)]>=16; break;
            default: break;
        }
        const uint8_t attr=recipe.attribute==1?a.core.intellect:a.core.strength;
        if(!wanted||attr<recipe.threshold||roll%7!=item%7)continue;
        bool enough=true;for(size_t k=0;k<resource_kind_count;++k)if(a.inventory[k]<recipe.inputs[k]){enough=false;break;}
        if(!enough)continue;
        for(size_t k=0;k<resource_kind_count;++k)a.inventory[k]-=recipe.inputs[k];
        a.items[item]=uint16_t(std::min<unsigned>(999U,unsigned(a.items[item])+recipe.batch));
        a.item_quality[item]=uint8_t(std::min<int>(100,35+int(a.core.intellect)/2+int(a.core.perception)/4+int(roll%15)));a.core.intellect=uint8_t(std::min(100,int(a.core.intellect)+(roll%8==0)));
        world.record({world.tick,uint16_t(EventType::Craft),id,a.location,int32_t(item),a.item_quality[item],a.x,a.y,0,0});
        return true;
    }
    return false;
}
void add_relation(Agent& agent,Id peer,int trust,int grudge,int affinity) {
    Relationship* slot=nullptr;
    for(auto& relation:agent.relations) { if(relation.peer==peer) { slot=&relation; break; } if(relation.peer==invalid_id&&!slot)slot=&relation; }
    if(!slot) slot=&agent.relations[peer%relationship_capacity];
    if(slot->peer!=peer) *slot={peer,0,0,0};
    slot->trust=int16_t(std::clamp(int(slot->trust)+trust,-100,100));
    slot->grudge=int16_t(std::clamp(int(slot->grudge)+grudge,-100,100));
    slot->affinity=int16_t(std::clamp(int(slot->affinity)+affinity,-100,100));
}

int resource_need(const Agent& a,size_t kind) noexcept {
    const int stock=a.inventory[kind];
    if(kind==size_t(ResourceKind::Food))return std::max(0,95-a.energy)*4+std::max(0,12-stock)*4;
    if(kind==size_t(ResourceKind::Ore))return std::max(0,10-stock)*3+(a.core.strength<35?28:0)+(a.traits.greed>65?12:0);
    if(kind==size_t(ResourceKind::Timber))return std::max(0,10-stock)*3+(a.core.strength<35?24:0);
    return std::max(0,6-stock)*4+(a.energy<62?24:0);
}
int relation_value(const Agent& a,Id peer,int16_t Relationship::*field) noexcept { for(const auto& r:a.relations)if(r.peer==peer)return r.*field; return 0; }
// F5: deterministic sub-cell anchoring. Purely a function of the supplied salt;
// never consumes the agent stream, so macro decisions stay identical.
void anchor_agent_micro(const WorldGrid& grid,Agent& agent,uint64_t salt) {
    const int axis=int(micro_per_macro_axis);
    agent.micro_x=uint8_t((salt>>0)%uint64_t(axis));
    agent.micro_y=uint8_t((salt>>4)%uint64_t(axis));
    agent.micro_fx=float((salt>>8)%1000ULL)/1000.f;
    agent.micro_fy=float((salt>>18)%1000ULL)/1000.f;
    if(!grid.empty()&&agent.x<grid.width()&&agent.y<grid.height())
        agent.position_height=micro_surface_height(grid.micro_at(uint32_t(agent.y)*grid.width()+agent.x,agent.micro_x,agent.micro_y));
}
// F5: idle sub-cell wander, about +/-0.1 micro per tick. It reuses the tick's
// already-drawn `roll` (no extra RNG/hash work, no stream consumption) and never
// touches the authoritative integer cell or standing height. F7: it is skipped
// while a visual leg is in flight so the leg's interpolation target stays fixed.
void wander_agent_micro(Agent& agent,uint32_t roll) {
    if(agent.destination!=invalid_id)return;
    if(agent.move_progress<1.f)return;
    const int dx=int((roll>>8)%201U)-100;
    const int dy=int((roll>>20)%201U)-100;
    agent.micro_fx=std::clamp(agent.micro_fx+float(dx)/1000.f,0.f,0.999f);
    agent.micro_fy=std::clamp(agent.micro_fy+float(dy)/1000.f,0.f,0.999f);
}
// F7 visual interpolation. These helpers only ever read the authoritative micro
// cell and write the rendering trail; no gameplay rule, RNG stream or hash term
// depends on them. `visual_micro_x/y` are global micro metres (macro*10 + micro +
// sub-cell offset), i.e. exactly what the LOCAL renderer draws.
float logical_visual_x(const Agent& agent) noexcept {
    return float(agent.x)*float(micro_per_macro_axis)+float(agent.micro_x)+agent.micro_fx;
}
float logical_visual_y(const Agent& agent) noexcept {
    return float(agent.y)*float(micro_per_macro_axis)+float(agent.micro_y)+agent.micro_fy;
}
void sync_visual(Agent& agent) noexcept {
    agent.visual_micro_x=logical_visual_x(agent);
    agent.visual_micro_y=logical_visual_y(agent);
    agent.visual_from_x=agent.visual_micro_x;
    agent.visual_from_y=agent.visual_micro_y;
    agent.move_progress=1.f;
}
void begin_visual_leg(Agent& agent) noexcept {
    // The leg starts where the agent is currently drawn, so a second move during
    // an unfinished leg continues from the visible position instead of jumping.
    agent.visual_from_x=agent.visual_micro_x;
    agent.visual_from_y=agent.visual_micro_y;
    agent.move_progress=0.f;
}
void advance_visual(Agent& agent) noexcept {
    const float target_x=logical_visual_x(agent);
    const float target_y=logical_visual_y(agent);
    if(agent.move_progress>=1.f) {
        // Idle: the drawn position tracks the authoritative cell (and its wander).
        agent.visual_micro_x=target_x;
        agent.visual_micro_y=target_y;
        return;
    }
    agent.move_progress=std::min(1.f,agent.move_progress+visual_move_speed);
    if(agent.move_progress>=1.f) {
        agent.visual_micro_x=target_x;
        agent.visual_micro_y=target_y;
        return;
    }
    agent.visual_micro_x=agent.visual_from_x+(target_x-agent.visual_from_x)*agent.move_progress;
    agent.visual_micro_y=agent.visual_from_y+(target_y-agent.visual_from_y)*agent.move_progress;
}

void begin_travel(Agent& a,const Edge& edge,const World& world) {
    a.destination=edge.to; a.travel_origin=edge.from; a.travel_waypoint=edge.crossing;
    const bool horizontal=world.region_y(edge.from)==world.region_y(edge.to);
    a.travel_axis=horizontal?0:1;
    const int boundary_x=horizontal?(world.region_x(edge.to)>world.region_x(edge.from)?int(world.region_x(edge.to))*region_size:std::min<int>(world.width,int(world.region_x(edge.to)+1)*region_size)-1):int(a.x);
    const int boundary_y=horizontal?int(world.region_y(edge.from))*region_size+edge.crossing:(world.region_y(edge.to)>world.region_y(edge.from)?int(world.region_y(edge.to))*region_size:std::min<int>(world.height,int(world.region_y(edge.to)+1)*region_size)-1);
    int gx=boundary_x,gy=boundary_y;
    if(horizontal) gy=boundary_y;
    else gx=int(world.region_x(edge.from))*region_size+edge.crossing;
    gx=std::clamp(gx,0,int(world.width)-1); gy=std::clamp(gy,0,int(world.height)-1);
    a.move_dx=int8_t((gx>a.x)-(gx<a.x)); a.move_dy=int8_t((gy>a.y)-(gy<a.y));
    const int distance=std::abs(gx-int(a.x))+std::abs(gy-int(a.y));
    // Keep room for a short terrain detour; exhaustion is handled as a clean cancel below.
    a.travel_left=uint16_t(std::min(65535,distance+int(region_size)*4+1));
}
void move_one_tile(Agent& a,uint64_t tick,Id id,World& world) {
    if(a.destination==invalid_id) return;
    const uint16_t old_x=a.x,old_y=a.y; const uint16_t dest=a.destination;
    const bool horizontal=world.region_y(a.travel_origin)==world.region_y(dest);
    int gx,gy;
    if(horizontal) { gx=world.region_x(dest)>world.region_x(a.travel_origin)?int(world.region_x(dest))*region_size:std::min<int>(world.width,int(world.region_x(dest)+1)*region_size)-1; gy=int(world.region_y(dest))*region_size+a.travel_waypoint; }
    else { gx=int(world.region_x(dest))*region_size+a.travel_waypoint; gy=world.region_y(dest)>world.region_y(a.travel_origin)?int(world.region_y(dest))*region_size:std::min<int>(world.height,int(world.region_y(dest)+1)*region_size)-1; }
    gx=std::clamp(gx,0,int(world.width)-1); gy=std::clamp(gy,0,int(world.height)-1);
    if(horizontal&&a.y!=gy) a.y=uint16_t(int(a.y)+(a.y<gy?1:-1)); else if(a.x!=gx) a.x=uint16_t(int(a.x)+(a.x<gx?1:-1)); else if(a.y!=gy) a.y=uint16_t(int(a.y)+(a.y<gy?1:-1));
    if(world.terrain_at(a.x,a.y)==TerrainKind::River){a.x=old_x;a.y=old_y;if(horizontal){int best_y=-1,best=INT_MAX;for(int fy=0;fy<world.height;++fy)for(int fx=std::max(0,int(a.x)-2);fx<=std::min<int>(world.width-1,int(a.x)+2);++fx)if(world.terrain_at(uint16_t(fx),uint16_t(fy))==TerrainKind::Ford&&std::abs(fy-int(a.y))<best){best=std::abs(fy-int(a.y));best_y=fy;}if(best_y>=0&&a.y!=best_y)a.y=uint16_t(int(a.y)+(a.y<best_y?1:-1));}else{for(int off:{-1,1}){const int nx=int(a.x)+off;if(nx>=0&&nx<world.width&&world.region_at(uint16_t(nx),a.y)==a.location&&world.terrain_at(uint16_t(nx),a.y)!=TerrainKind::River){a.x=uint16_t(nx);a.travel_waypoint=uint16_t(nx-int(world.region_x(dest))*region_size);break;}}}}
    if(a.travel_left)--a.travel_left;
    const auto ground=world.terrain_at(a.x,a.y); if(a.energy>0)a.energy-=ground==TerrainKind::Mountain?std::max(1,3-int(a.core.endurance)/35):1;
    a.core.endurance=uint8_t(std::min(100,int(a.core.endurance)+(tick%80==0)));a.core.agility=uint8_t(std::min(100,int(a.core.agility)+(tick%96==0)));
    if(a.x==gx&&a.y==gy) { const Id origin=a.travel_origin;const bool migration=a.migrating;world.record_presence({tick+1,id,a.generation,a.location,dest,PresenceKind::Change});a.location=dest; a.destination=a.travel_origin=invalid_id; a.move_dx=a.move_dy=0; a.travel_left=0;a.migrating=false;if(migration)world.record({tick,uint16_t(EventType::Migration),id,dest,0,origin,old_x,old_y,int8_t((int(a.x)>old_x)-(int(a.x)<old_x)),int8_t((int(a.y)>old_y)-(int(a.y)<old_y))}); }
    else if(a.travel_left==0) {
        // A bad crossing or an impassable terrain edge must never leave an agent
        // in a zero-distance travel state. Resume local survival decisions next tick.
        a.location=world.region_at(a.x,a.y);
        a.destination=a.travel_origin=invalid_id; a.migrating=false;
        a.travel_waypoint=0; a.move_dx=a.move_dy=0;
    }
    if(a.x!=old_x||a.y!=old_y) {
        // Standing position is macro-tile local; entering a macro picks a
        // deterministic random micro cell + sub-cell offset. Micro state only:
        // macro movement and its RNG stream are untouched.
        anchor_agent_micro(world.grid,a,mix64(world.seed^(uint64_t(id)<<32)^tick^
                                               (uint64_t(old_x)<<16)^uint64_t(old_y)^0x6d696372ULL));
        // F7: glide from the previous drawn position to the new cell. The integer
        // position already changed, exactly as before; only the visual trail lags.
        begin_visual_leg(a);
    }
}
}

namespace {
// Macro terrain -> the 1 m material it is made of, plus base elevation and a
// moisture bucket. Fine variation is layered on per micro cell from the
// dedicated micro RNG stream.
struct MicroBase { uint8_t elevation; uint8_t moisture; MicroTerrain terrain; };
constexpr MicroBase micro_base(TerrainKind kind) noexcept {
    switch(kind) {
        case TerrainKind::Plains:    return {128,6,MicroTerrain::Meadow};
        case TerrainKind::Forest:    return {140,12,MicroTerrain::Shrub};
        case TerrainKind::Mountain:  return {220,3,MicroTerrain::Rock};
        case TerrainKind::River:     return {40,15,MicroTerrain::Water};
        case TerrainKind::Ford:      return {48,14,MicroTerrain::Sand};
        case TerrainKind::OreVein:   return {200,2,MicroTerrain::Ore};
        case TerrainKind::HerbGrove: return {150,11,MicroTerrain::Herbs};
        default:                     return {128,6,MicroTerrain::Meadow};
    }
}
constexpr MicroTerrain micro_variant(MicroTerrain terrain) noexcept {
    switch(terrain) {
        case MicroTerrain::Meadow: return MicroTerrain::Grass;
        case MicroTerrain::Grass:  return MicroTerrain::Meadow;
        case MicroTerrain::Shrub:  return MicroTerrain::Grass;
        case MicroTerrain::Dirt:   return MicroTerrain::Meadow;
        case MicroTerrain::Rock:   return MicroTerrain::Dirt;
        case MicroTerrain::Water:  return MicroTerrain::Sand;
        case MicroTerrain::Sand:   return MicroTerrain::Water;
        case MicroTerrain::Ore:    return MicroTerrain::Rock;
        case MicroTerrain::Herbs:  return MicroTerrain::Grass;
        default:                   return MicroTerrain::Meadow;
    }
}
// Terrain contribution to the walkable surface, in block levels. Water sits at
// 0 so ford/sand banks read as the low ground; rock and ore read as high ground.
constexpr int micro_terrain_surface(MicroTerrain terrain) noexcept {
    switch(terrain) {
        case MicroTerrain::Water:  return 0;
        case MicroTerrain::Sand:   return 1;
        case MicroTerrain::Shrub:  return 2;
        case MicroTerrain::Dirt:   return 2;
        case MicroTerrain::Meadow: return 3;
        case MicroTerrain::Grass:  return 3;
        case MicroTerrain::Herbs:  return 3;
        case MicroTerrain::Ore:    return 5;
        case MicroTerrain::Rock:   return 6;
        default:                   return 3;
    }
}
// City bias: near a region centre the heightmap is pulled into a low, even,
// buildable plateau; in the open field it follows the fine elevation. Both are
// pure functions of (terrain, elevation, variation) so the pass is replayable.
constexpr uint8_t compute_base_height(MicroTerrain terrain,uint8_t elevation,uint32_t variation,bool city_biased) noexcept {
    int base=int(elevation)/32+micro_terrain_surface(terrain);
    if(city_biased) {
        base=std::clamp(base,2,6);
        base=(base/2)*2;
    } else {
        base=std::clamp(base+int(variation%3U)-1,0,15);
    }
    return uint8_t(std::clamp(base,0,15));
}
constexpr bool city_biased_macro(uint16_t macro_x,uint16_t macro_y) noexcept {
    const int centre=int(region_size)/2;
    int lx=int(macro_x%region_size)-centre;if(lx<0)lx=-lx;
    int ly=int(macro_y%region_size)-centre;if(ly<0)ly=-ly;
    return lx<=3&&ly<=3;
}
inline uint32_t micro_variation(uint64_t stream,size_t macro_index,uint8_t mx,uint8_t my) noexcept {
    const uint64_t h=mix64(stream^(uint64_t(macro_index)*0x9e3779b97f4a7c15ULL)^(uint64_t(my)*0xbf58476d1ce4e5b9ULL)^(uint64_t(mx)*0x94d049bb133111ebULL));
    return uint32_t(h>>32);
}
}

void build_micro_grid(WorldGrid& grid,uint64_t seed,uint16_t macro_width,uint16_t macro_height,const std::vector<TerrainKind>& macro_terrain) {
    grid.resize(macro_width,macro_height);
    const uint64_t stream=rng_stream_seed(seed,RngStreamId::WorldMicro);
    for(size_t mi=0;mi<grid.macro_count();++mi) {
        MacroCell& macro=grid.macro_at(uint32_t(mi));
        const MicroBase base=micro_base(mi<macro_terrain.size()?macro_terrain[mi]:TerrainKind::Plains);
        const bool city_bias=city_biased_macro(uint16_t(mi%macro_width),uint16_t(mi/macro_width));
        uint32_t elevation_sum=0,moisture_sum=0;
        for(uint8_t my=0;my<micro_per_macro_axis;++my)for(uint8_t mx=0;mx<micro_per_macro_axis;++mx) {
            const uint32_t v=micro_variation(stream,mi,mx,my);
            MicroCell cell{};
            cell.elevation=uint8_t(std::clamp(int(base.elevation)+int(v%25)-12,0,255));
            const uint8_t moisture=uint8_t(std::clamp(int(base.moisture)+int((v>>8)%5)-2,0,15));
            MicroTerrain terrain=base.terrain;
            if(((v>>13)%16U)==0U)terrain=micro_variant(base.terrain);
            set_micro_terrain(cell,terrain);
            set_micro_moisture(cell,moisture);
            cell.base_height=compute_base_height(terrain,cell.elevation,v,city_bias);
            macro.micros[size_t(my)*micro_per_macro_axis+mx]=cell;
            elevation_sum+=cell.elevation;moisture_sum+=moisture;
        }
        macro.mean_elevation=uint8_t(elevation_sum/micro_per_macro_area);
        macro.mean_moisture=uint8_t(moisture_sum/micro_per_macro_area);
    }
}

// ---------------------------------------------------------------------------
// F4 block geometry / component scans / clay placement
// ---------------------------------------------------------------------------
namespace {
inline bool bit_test(const std::vector<uint64_t>& bits,size_t index) noexcept {
    return index/64<bits.size()&&((bits[index/64]>>(index%64))&1ULL)!=0;
}
inline void bit_set(std::vector<uint64_t>& bits,size_t index) noexcept {
    if(index/64<bits.size())bits[index/64]|=uint64_t(1)<<(index%64);
}
inline void bit_clear(std::vector<uint64_t>& bits,size_t index) noexcept {
    if(index/64<bits.size())bits[index/64]&=~(uint64_t(1)<<(index%64));
}
// Global-micro-index geometry shared by ring detection and the renderer.
inline int global_micro_axis() noexcept { return int(micro_per_macro_axis); }
inline uint32_t global_micro_index(const WorldGrid& grid,int gx,int gy) noexcept {
    const int axis=global_micro_axis();
    return (uint32_t(gy/axis)*grid.width()+uint32_t(gx/axis))*micro_per_macro_area+
           uint32_t(gy%axis)*micro_per_macro_axis+uint32_t(gx%axis);
}
inline int global_micro_x(const WorldGrid& grid,uint32_t index) noexcept {
    const int axis=global_micro_axis();
    const uint32_t macro=index/micro_per_macro_area;
    return int(macro%grid.width())*axis+int(index%micro_per_macro_axis);
}
inline int global_micro_y(const WorldGrid& grid,uint32_t index) noexcept {
    const int axis=global_micro_axis();
    const uint32_t macro=index/micro_per_macro_area;
    return int(macro/grid.width())*axis+int((index%micro_per_macro_area)/micro_per_macro_axis);
}
inline bool micro_occupied(const WorldGrid& grid,uint32_t index) noexcept {
    return index<grid.micro_count()&&grid.micro_at(index).block_count>0;
}
// One connected component of placed blocks plus the free micro cells it
// encloses. The component and interior are sorted so callers can binary-search
// them; the interior is what makes the loop a "closed ring".
struct ComponentScan {
    int min_gx{0}, max_gx{-1}, min_gy{0}, max_gy{-1};
    bool has_interior{false};
};
// BFS the 4-connected component of placed blocks around `seed`, then flood the
// component's (one-cell padded) bounding box from its free border. Any free
// cell the flood cannot reach is enclosed by blocks. Bounded by
// city_scan_max_cells / city_bbox_max_cells; returns false (and clears its
// scratch) when the component is not occupied, truncated, or too large.
bool scan_block_component(const WorldGrid& grid,uint32_t seed,
                          std::vector<uint32_t>& queue,std::vector<uint32_t>& component,
                          std::vector<uint32_t>& interior,std::vector<uint32_t>& flood_queue,
                          std::vector<uint64_t>& scan_bits,std::vector<uint8_t>& flood_marks,
                          ComponentScan& out) {
    out=ComponentScan{};
    if(grid.empty()||!micro_occupied(grid,seed))return false;
    const int axis=global_micro_axis();
    const int world_w=int(grid.width())*axis, world_h=int(grid.height())*axis;
    component.clear(); interior.clear(); queue.clear();
    queue.push_back(seed);
    bit_set(scan_bits,seed);
    int minx=world_w,miny=world_h,maxx=-1,maxy=-1;
    size_t head=0;
    bool truncated=false;
    while(head<queue.size()) {
        const uint32_t index=queue[head++];
        component.push_back(index);
        if(component.size()>city_scan_max_cells){truncated=true;break;}
        const int gx=global_micro_x(grid,index), gy=global_micro_y(grid,index);
        minx=std::min(minx,gx); maxx=std::max(maxx,gx);
        miny=std::min(miny,gy); maxy=std::max(maxy,gy);
        const int neighbour_x[4]={gx-1,gx+1,gx,gx};
        const int neighbour_y[4]={gy,gy,gy-1,gy+1};
        for(int k=0;k<4;++k) {
            const int nx=neighbour_x[k], ny=neighbour_y[k];
            if(nx<0||ny<0||nx>=world_w||ny>=world_h)continue;
            const uint32_t next=global_micro_index(grid,nx,ny);
            if(!micro_occupied(grid,next)||bit_test(scan_bits,next))continue;
            bit_set(scan_bits,next);
            queue.push_back(next);
        }
    }
    const auto release=[&]() {
        for(uint32_t index:queue)bit_clear(scan_bits,index);
        queue.clear(); component.clear(); interior.clear();
    };
    if(truncated||component.empty()){release();return false;}
    out.min_gx=minx; out.max_gx=maxx; out.min_gy=miny; out.max_gy=maxy;
    const int x0=std::max(0,minx-1),x1=std::min(world_w-1,maxx+1);
    const int y0=std::max(0,miny-1),y1=std::min(world_h-1,maxy+1);
    const size_t box_w=size_t(x1-x0+1), box_h=size_t(y1-y0+1);
    if(box_w*box_h>city_bbox_max_cells){release();return false;}
    if(flood_marks.size()<box_w*box_h)flood_marks.resize(box_w*box_h);
    std::fill(flood_marks.begin(),flood_marks.begin()+std::ptrdiff_t(box_w*box_h),uint8_t{0});
    flood_queue.clear();
    auto local_free=[&](int lx,int ly) {
        return !micro_occupied(grid,global_micro_index(grid,x0+lx,y0+ly));
    };
    // A local mark/queue over the padded bbox; local index = ly*box_w + lx.
    auto try_seed=[&](int lx,int ly) {
        const size_t local=size_t(ly)*box_w+size_t(lx);
        if(flood_marks[local]||!local_free(lx,ly))return;
        flood_marks[local]=1;
        flood_queue.push_back(uint32_t(local));
    };
    for(int lx=0;lx<int(box_w);++lx){try_seed(lx,0); if(box_h>1)try_seed(lx,int(box_h)-1);}
    for(int ly=0;ly<int(box_h);++ly){try_seed(0,ly); if(box_w>1)try_seed(int(box_w)-1,ly);}
    for(size_t cursor=0;cursor<flood_queue.size();++cursor) {
        const size_t local=flood_queue[cursor];
        const int lx=int(local%box_w), ly=int(local/box_w);
        const int step_x[4]={-1,1,0,0}, step_y[4]={0,0,-1,1};
        for(int k=0;k<4;++k) {
            const int nx=lx+step_x[k], ny=ly+step_y[k];
            if(nx<0||ny<0||nx>=int(box_w)||ny>=int(box_h))continue;
            const size_t next=size_t(ny)*box_w+size_t(nx);
            if(flood_marks[next]||!local_free(nx,ny))continue;
            flood_marks[next]=1;
            flood_queue.push_back(uint32_t(next));
        }
    }
    for(int ly=0;ly<int(box_h)&&interior.size()<=city_bbox_max_cells;++ly)
        for(int lx=0;lx<int(box_w);++lx) {
            const size_t local=size_t(ly)*box_w+size_t(lx);
            if(flood_marks[local])continue;
            const int gx=x0+lx, gy=y0+ly;
            const uint32_t index=global_micro_index(grid,gx,gy);
            if(micro_occupied(grid,index))continue;
            interior.push_back(index);
            if(interior.size()>city_bbox_max_cells)break;
        }
    out.has_interior=!interior.empty();
    for(uint32_t index:component)bit_clear(scan_bits,index);
    queue.clear();
    std::sort(component.begin(),component.end());
    std::sort(interior.begin(),interior.end());
    return true;
}
// Deterministic clay: one node on a river/ford bank macro out of every four,
// placed on a non-water micro cell that touches water. Uses the existing
// WorldMicro stream seed with a salt (no new stream id, no stateful PRNG).
void generate_clay_nodes(World& world,std::vector<ClayNode>& nodes) {
    nodes.clear();
    nodes.reserve(clay_node_limit);
    if(world.grid.empty()||world.terrain.size()!=world.grid.macro_count())return;
    const uint64_t stream=rng_stream_seed(world.seed,RngStreamId::WorldMicro)^0x434c41594e4f4445ULL;
    const int axis=global_micro_axis();
    auto riverish=[&](int mx,int my)->bool {
        if(mx<0||my<0||mx>=int(world.width)||my>=int(world.height))return false;
        const TerrainKind kind=world.terrain[size_t(my)*world.width+size_t(mx)];
        return kind==TerrainKind::River||kind==TerrainKind::Ford;
    };
    for(size_t macro=0;macro<world.grid.macro_count()&&nodes.size()<clay_node_limit;++macro) {
        const uint16_t mx=uint16_t(macro%world.width), my=uint16_t(macro/world.width);
        if(!riverish(mx,my)&&!riverish(mx-1,my)&&!riverish(mx+1,my)&&!riverish(mx,my-1)&&!riverish(mx,my+1))continue;
        const uint64_t hash=mix64(stream^uint64_t(macro)*0x9e3779b97f4a7c15ULL);
        if(hash%4!=0)continue;
        const size_t start=size_t((hash>>8)%micro_per_macro_area);
        uint32_t found=UINT32_MAX;
        for(size_t k=0;k<micro_per_macro_area;++k) {
            const size_t offset=(start+k)%micro_per_macro_area;
            const uint8_t ux=uint8_t(offset%micro_per_macro_axis), uy=uint8_t(offset/micro_per_macro_axis);
            const uint32_t macro_index=uint32_t(macro);
            if(micro_terrain(world.grid.micro_at(macro_index,ux,uy))==MicroTerrain::Water)continue;
            const int gx=int(mx)*axis+int(ux), gy=int(my)*axis+int(uy);
            const int neighbour_x[4]={gx-1,gx+1,gx,gx};
            const int neighbour_y[4]={gy,gy,gy-1,gy+1};
            bool touches_water=false;
            for(int d=0;d<4&&!touches_water;++d) {
                const int nx=neighbour_x[d], ny=neighbour_y[d];
                if(nx<0||ny<0||nx>=int(world.grid.width())*axis||ny>=int(world.grid.height())*axis)continue;
                const uint32_t neighbour=global_micro_index(world.grid,nx,ny);
                touches_water=micro_terrain(world.grid.micro_at(neighbour))==MicroTerrain::Water;
            }
            if(touches_water){found=global_micro_index(world.grid,gx,gy);break;}
        }
        if(found==UINT32_MAX)continue;
        ClayNode node; node.micro_index=found; node.amount=uint16_t(24+(hash>>24)%73);
        nodes.push_back(node);
    }
    std::sort(nodes.begin(),nodes.end(),[](const ClayNode& a,const ClayNode& b){return a.micro_index<b.micro_index;});
}
// F7 stone: one permanent outcrop per mountain macro cell, placed on a
// deterministic rotated non-water micro cell. Pure function of seed + terrain +
// micro grid (WorldMicro stream + a fixed salt, no new stream id, no stateful
// PRNG), so load() can regenerate it without persisting anything.
void generate_stone_nodes(World& world,std::vector<StoneNode>& nodes) {
    nodes.clear();
    nodes.reserve(stone_node_limit);
    if(world.grid.empty()||world.terrain.size()!=world.grid.macro_count())return;
    const uint64_t stream=rng_stream_seed(world.seed,RngStreamId::WorldMicro)^0x53544f4e454f5554ULL;
    for(size_t macro=0;macro<world.grid.macro_count()&&nodes.size()<stone_node_limit;++macro) {
        if(world.terrain[macro]!=TerrainKind::Mountain)continue;
        const uint16_t mx=uint16_t(macro%world.width), my=uint16_t(macro/world.width);
        const uint64_t hash=mix64(stream^uint64_t(macro)*0x9e3779b97f4a7c15ULL);
        const size_t start=size_t((hash>>8)%micro_per_macro_area);
        uint32_t found=UINT32_MAX;
        for(size_t k=0;k<micro_per_macro_area;++k) {
            const size_t offset=(start+k)%micro_per_macro_area;
            const uint8_t ux=uint8_t(offset%micro_per_macro_axis), uy=uint8_t(offset/micro_per_macro_axis);
            if(micro_terrain(world.grid.micro_at(uint32_t(macro),ux,uy))==MicroTerrain::Water)continue;
            found=global_micro_index(world.grid,int(mx)*int(micro_per_macro_axis)+int(ux),
                                     int(my)*int(micro_per_macro_axis)+int(uy));
            break;
        }
        if(found==UINT32_MAX)continue;
        StoneNode node; node.micro_index=found;
        nodes.push_back(node);
    }
    std::sort(nodes.begin(),nodes.end(),[](const StoneNode& a,const StoneNode& b){return a.micro_index<b.micro_index;});
}
} // namespace

// ---------------------------------------------------------------------------
// F6 minimal JSON reader for the external patroll corpus (no dependency)
// ---------------------------------------------------------------------------
namespace {
struct JsonValue {
    enum class Type : uint8_t { Null, Bool, Number, String, Array, Object };
    Type type{Type::Null};
    bool boolean{};
    double number{};
    std::string text;
    std::vector<JsonValue> array;
    std::vector<std::pair<std::string,JsonValue>> object;
    const JsonValue* find(std::string_view key) const {
        if(type!=Type::Object)return nullptr;
        for(const auto& entry:object)if(entry.first==key)return &entry.second;
        return nullptr;
    }
};
void append_utf8(std::string& out,unsigned cp) {
    if(cp<0x80)out.push_back(char(cp));
    else if(cp<0x800){out.push_back(char(0xC0|(cp>>6)));out.push_back(char(0x80|(cp&0x3F)));}
    else if(cp<0x10000){out.push_back(char(0xE0|(cp>>12)));out.push_back(char(0x80|((cp>>6)&0x3F)));out.push_back(char(0x80|(cp&0x3F)));}
    else {out.push_back(char(0xF0|(cp>>18)));out.push_back(char(0x80|((cp>>12)&0x3F)));out.push_back(char(0x80|((cp>>6)&0x3F)));out.push_back(char(0x80|(cp&0x3F)));}
}
class JsonReader {
public:
    explicit JsonReader(const std::string& text):text_(text){}
    bool parse(JsonValue& out,std::string& error) {
        skip();
        if(!value(out,error))return false;
        skip();
        if(position_!=text_.size()){error="trailing characters after the JSON value";return false;}
        return true;
    }
private:
    const std::string& text_;
    size_t position_{};
    void skip() {
        while(position_<text_.size()) {
            const char c=text_[position_];
            if(c==' '||c=='\t'||c=='\n'||c=='\r'){++position_;continue;}
            break;
        }
    }
    bool value(JsonValue& out,std::string& error) {
        if(position_>=text_.size()){error="unexpected end of JSON";return false;}
        const char c=text_[position_];
        if(c=='{')return object_value(out,error);
        if(c=='[')return array_value(out,error);
        if(c=='"'){out.type=JsonValue::Type::String;return string_value(out.text,error);}
        if(c=='t'||c=='f'||c=='n') {
            auto literal=[&](std::string_view word)->bool {
                if(text_.compare(position_,word.size(),word)!=0)return false;
                position_+=word.size();return true;
            };
            if(literal("true")){out.type=JsonValue::Type::Bool;out.boolean=true;return true;}
            if(literal("false")){out.type=JsonValue::Type::Bool;out.boolean=false;return true;}
            if(literal("null")){out.type=JsonValue::Type::Null;return true;}
            error="invalid JSON literal";return false;
        }
        if(c=='-'||(c>='0'&&c<='9')) {
            char* end=nullptr;
            const double number=std::strtod(text_.c_str()+position_,&end);
            if(end==text_.c_str()+position_){error="invalid JSON number";return false;}
            position_=size_t(end-text_.c_str());
            out.type=JsonValue::Type::Number;out.number=number;return true;
        }
        error=std::string("unexpected character '")+c+"' in JSON";return false;
    }
    bool string_value(std::string& out,std::string& error) {
        if(position_>=text_.size()||text_[position_]!='"'){error="expected a JSON string";return false;}
        ++position_;
        out.clear();
        while(position_<text_.size()) {
            const char c=text_[position_++];
            if(c=='"')return true;
            if(c!='\\'){out.push_back(c);continue;}
            if(position_>=text_.size()){error="truncated JSON escape";return false;}
            const char escape=text_[position_++];
            switch(escape) {
                case '"':out.push_back('"');break;
                case '\\':out.push_back('\\');break;
                case '/':out.push_back('/');break;
                case 'b':out.push_back('\b');break;
                case 'f':out.push_back('\f');break;
                case 'n':out.push_back('\n');break;
                case 'r':out.push_back('\r');break;
                case 't':out.push_back('\t');break;
                case 'u': {
                    if(position_+4>text_.size()){error="truncated JSON unicode escape";return false;}
                    unsigned cp=0;
                    for(int i=0;i<4;++i) {
                        const char h=text_[position_++];
                        cp<<=4;
                        if(h>='0'&&h<='9')cp|=unsigned(h-'0');
                        else if(h>='a'&&h<='f')cp|=unsigned(h-'a'+10);
                        else if(h>='A'&&h<='F')cp|=unsigned(h-'A'+10);
                        else {error="invalid JSON unicode escape";return false;}
                    }
                    append_utf8(out,cp);
                    break;
                }
                default:error="unknown JSON escape";return false;
            }
        }
        error="unterminated JSON string";return false;
    }
    bool array_value(JsonValue& out,std::string& error) {
        ++position_;
        out.type=JsonValue::Type::Array;
        skip();
        if(position_<text_.size()&&text_[position_]==']'){++position_;return true;}
        for(;;) {
            JsonValue element;
            skip();
            if(!value(element,error))return false;
            out.array.push_back(std::move(element));
            skip();
            if(position_>=text_.size()){error="unterminated JSON array";return false;}
            if(text_[position_]==','){++position_;continue;}
            if(text_[position_]==']'){++position_;return true;}
            error="expected ',' or ']' in JSON array";return false;
        }
    }
    bool object_value(JsonValue& out,std::string& error) {
        ++position_;
        out.type=JsonValue::Type::Object;
        skip();
        if(position_<text_.size()&&text_[position_]=='}'){++position_;return true;}
        for(;;) {
            skip();
            std::string key;
            if(!string_value(key,error))return false;
            skip();
            if(position_>=text_.size()||text_[position_]!=':'){error="expected ':' in JSON object";return false;}
            ++position_;
            JsonValue element;
            skip();
            if(!value(element,error))return false;
            out.object.emplace_back(std::move(key),std::move(element));
            skip();
            if(position_>=text_.size()){error="unterminated JSON object";return false;}
            if(text_[position_]==','){++position_;continue;}
            if(text_[position_]=='}'){++position_;return true;}
            error="expected ',' or '}' in JSON object";return false;
        }
    }
};
bool parse_json(const std::string& text,JsonValue& out,std::string& error) {
    JsonReader reader(text);
    return reader.parse(out,error);
}
} // namespace

void World::build_clay_nodes() { generate_clay_nodes(*this,clay_nodes); }
void World::build_stone_nodes() { generate_stone_nodes(*this,stone_nodes); }

void World::sync_agent_visual(Id agent) noexcept {
    if(agent>=agents.size()||!agents[agent].active)return;
    sync_visual(agents[agent]);
}

void World::register_builtin_content() {
    block_types_.clear(); block_type_names_.clear(); tool_types_.clear(); tool_type_names_.clear();
    register_block_type("core.dirt",1,0,1);
    register_block_type("core.wood",2,0,2);
    register_block_type("core.stone",3,1,3);
    // F4 appends the kiln after the F2 built-ins so core ids 1..3 stay stable.
    register_block_type("core.kiln",2,1,4);
    kiln_block_type_=Id(block_types_.size());
    // F5 appends the brick block used by the default blueprint.
    register_block_type("core.brick",2,0,5);
    brick_block_type_=Id(block_types_.size());
    register_tool("core.flint",1,0);
    register_tool("core.bronze",2,34);
    register_tool("core.steel",3,67);
    register_builtin_blueprints();
    register_builtin_faiths();
}
void World::register_builtin_blueprints() {
    blueprints_.clear();
    kiln_blueprint_=invalid_blueprint;
    if(brick_block_type_!=invalid_id) {
        Blueprint hut;
        hut.id=BlueprintId(blueprints_.size());
        hut.name="core.hut";
        hut.priority=hut_blueprint_priority;
        // A 2x1 footprint, two blocks high: the top cells force the builder to
        // climb onto the lower block before placing them.
        hut.cells.push_back({0,0,0,uint8_t(brick_block_type_)});
        hut.cells.push_back({1,0,0,uint8_t(brick_block_type_)});
        hut.cells.push_back({0,0,1,uint8_t(brick_block_type_)});
        hut.cells.push_back({1,0,1,uint8_t(brick_block_type_)});
        blueprints_.push_back(std::move(hut));
    }
    // F7: the economy bootstrap structure. One 1x1x1 block, built from one piece
    // of gathered stone and placed as a core.kiln block (block id 4), because
    // that is the type fire_brick()/has_kiln_ detect. Id 1 (core.hut stays 0).
    if(kiln_block_type_!=invalid_id) {
        Blueprint kiln;
        kiln.id=BlueprintId(blueprints_.size());
        kiln.name="core.kiln";
        kiln.priority=kiln_blueprint_priority;
        kiln.cells.push_back({0,0,0,uint8_t(kiln_block_type_)});
        kiln_blueprint_=kiln.id;
        blueprints_.push_back(std::move(kiln));
    }
}
bool World::register_block_type(std::string_view id,uint8_t hardness,uint8_t required_tool_tier,uint32_t material_tag) {
    if(id.empty()) { last_action_error_="block type registration rejected: empty id"; return false; }
    if(std::find(block_type_names_.begin(),block_type_names_.end(),id)!=block_type_names_.end()) return false;
    if(block_types_.size()>=255) { last_action_error_="block type registration rejected: registry full (max 255 ids)"; return false; }
    BlockType type; type.id=Id(block_types_.size()+1); type.hardness=hardness;
    type.required_tool_tier=required_tool_tier; type.material_tag=material_tag;
    block_types_.push_back(type); block_type_names_.emplace_back(id);
    return true;
}
bool World::register_tool(std::string_view id,uint8_t tier,uint8_t min_quality) {
    if(id.empty()) { last_action_error_="tool registration rejected: empty id"; return false; }
    if(std::find(tool_type_names_.begin(),tool_type_names_.end(),id)!=tool_type_names_.end()) return false;
    if(tool_types_.size()>=255) { last_action_error_="tool registration rejected: registry full (max 255 ids)"; return false; }
    ToolType type; type.id=Id(tool_types_.size()+1); type.tier=tier; type.min_quality=min_quality;
    tool_types_.push_back(type); tool_type_names_.emplace_back(id);
    return true;
}
bool World::register_policy(std::string_view id,PolicyCallback callback) {
    if(id.empty()||!callback) { mod_errors_.push_back("policy registration rejected: empty id or empty callback"); return false; }
    // Only policies the engine knows how to invoke are accepted. Accepting an
    // unknown name would be a silent no-op, which the no-break rules forbid.
    if(id!="mayor_selection") {
        mod_errors_.push_back("policy registration rejected: unknown policy '"+std::string(id)+"' (the engine invokes 'mayor_selection')");
        return false;
    }
    const size_t owner=mods_.empty()?size_t(-1):mods_.size()-1;
    for(const PolicyEntry& entry:policies_) if(entry.name==id&&entry.owner==owner) {
        mod_errors_.push_back("policy registration rejected: duplicate '"+std::string(id)+"' from the same mod");
        return false;
    }
    if(policies_.size()>=32) { mod_errors_.push_back("policy registration rejected: policy registry full (max 32)"); return false; }
    policies_.push_back({std::string(id),std::move(callback),owner});
    policy_names_.emplace_back(id);
    return true;
}
std::string_view World::block_type_name(Id id) const noexcept {
    if(id==0||id>block_type_names_.size()) return "unknown";
    return block_type_names_[id-1];
}
uint8_t World::tool_tier(Id agent) const noexcept {
    if(agent>=agents.size()||agents[agent].items[size_t(ItemKind::Tool)]==0)return 0;
    const uint8_t quality=agents[agent].item_quality[size_t(ItemKind::Tool)];
    uint8_t best=0;
    for(const ToolType& tool:tool_types_) if(quality>=tool.min_quality&&tool.tier>best) best=tool.tier;
    return best?best:1;
}

bool World::adjacent_kiln(Id agent) const noexcept {
    if(agent>=agents.size()||grid.empty()||kiln_block_type_==invalid_id)return false;
    const Agent& a=agents[agent];
    if(a.x>=width||a.y>=height)return false;
    for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx) {
        const int mx=int(a.x)+dx,my=int(a.y)+dy;
        if(mx<0||my<0||mx>=int(width)||my>=int(height))continue;
        for(int uy=0;uy<int(micro_per_macro_axis);++uy)for(int ux=0;ux<int(micro_per_macro_axis);++ux) {
            // Only the metre cells around the agent count as "adjacent"; the
            // agent's own cell is included so standing on a kiln also works.
            const int gx=mx*int(micro_per_macro_axis)+ux,gy=my*int(micro_per_macro_axis)+uy;
            const int ax=int(a.x)*int(micro_per_macro_axis)+int(a.micro_x);
            const int ay=int(a.y)*int(micro_per_macro_axis)+int(a.micro_y);
            if(std::abs(gx-ax)>block_horizontal_reach||std::abs(gy-ay)>block_horizontal_reach)continue;
            const MicroCell& cell=grid.micro_at(uint32_t(my)*width+uint32_t(mx),uint16_t(ux),uint16_t(uy));
            if(micro_top_block(cell)==kiln_block_type_)return true;
        }
    }
    return false;
}

bool World::gather_clay(Id agent,std::string* diagnostic) {
    auto fail=[&](const std::string& message){last_action_error_=message;if(diagnostic)*diagnostic=message;return false;};
    if(agent>=agents.size()||!agents[agent].active)return fail("gather_clay rejected: agent "+std::to_string(agent)+" is not active");
    if(grid.empty())return fail("gather_clay rejected: world has no micro grid");
    Agent& a=agents[agent];
    if(a.x>=width||a.y>=height)return fail("gather_clay rejected: agent "+std::to_string(agent)+" is outside the world");
    const int ax=int(a.x)*int(micro_per_macro_axis)+int(a.micro_x);
    const int ay=int(a.y)*int(micro_per_macro_axis)+int(a.micro_y);
    ClayNode* node=nullptr;
    for(ClayNode& candidate:clay_nodes) {
        if(candidate.amount==0)continue;
        const int nx=global_micro_x(grid,candidate.micro_index),ny=global_micro_y(grid,candidate.micro_index);
        if(std::abs(nx-ax)<=int(block_horizontal_reach)&&std::abs(ny-ay)<=int(block_horizontal_reach)){node=&candidate;break;}
    }
    if(!node)return fail("gather_clay rejected: no clay node within reach of agent "+std::to_string(agent)+" at micro ("+std::to_string(ax)+","+std::to_string(ay)+")");
    const uint8_t tier=tool_tier(agent);
    if(tier<clay_required_tool_tier)return fail("gather_clay rejected: clay requires tool tier "+std::to_string(clay_required_tool_tier)+"; agent "+std::to_string(agent)+" has tier "+std::to_string(tier));
    if(a.energy<1)return fail("gather_clay rejected: agent "+std::to_string(agent)+" has no energy");
    const uint16_t yield=uint16_t(1+int(a.core.strength)/40+(tier>=2?1:0));
    const uint16_t take=uint16_t(std::min<int>({int(yield),int(node->amount),int(clay_inventory_cap)-int(a.clay)}));
    if(!take)return fail("gather_clay rejected: agent "+std::to_string(agent)+" already carries "+std::to_string(a.clay)+" clay (cap "+std::to_string(clay_inventory_cap)+")");
    node->amount=uint16_t(node->amount-take);
    a.clay=uint16_t(a.clay+take);
    --a.energy;
    record({tick,uint16_t(EventType::ClayGathered),agent,node->micro_index,int32_t(take),node->micro_index,a.x,a.y,0,0});
    if(diagnostic)diagnostic->clear();
    last_action_error_.clear();
    return true;
}

// F7: gather stone from a permanent outcrop. Same reach/tool/energy rules as
// clay; unlike clay the outcrop does not deplete, so no amount is stored.
bool World::gather_stone(Id agent,std::string* diagnostic) {
    auto fail=[&](const std::string& message){last_action_error_=message;if(diagnostic)*diagnostic=message;return false;};
    if(agent>=agents.size()||!agents[agent].active)return fail("gather_stone rejected: agent "+std::to_string(agent)+" is not active");
    if(grid.empty())return fail("gather_stone rejected: world has no micro grid");
    if(stone_nodes.empty())return fail("gather_stone rejected: the world has no stone outcrop (no mountain terrain)");
    Agent& a=agents[agent];
    if(a.x>=width||a.y>=height)return fail("gather_stone rejected: agent "+std::to_string(agent)+" is outside the world");
    const int ax=int(a.x)*int(micro_per_macro_axis)+int(a.micro_x);
    const int ay=int(a.y)*int(micro_per_macro_axis)+int(a.micro_y);
    const StoneNode* node=nullptr;
    for(const StoneNode& candidate:stone_nodes) {
        const int nx=global_micro_x(grid,candidate.micro_index),ny=global_micro_y(grid,candidate.micro_index);
        if(std::abs(nx-ax)<=int(block_horizontal_reach)&&std::abs(ny-ay)<=int(block_horizontal_reach)){node=&candidate;break;}
    }
    if(!node)return fail("gather_stone rejected: no stone outcrop within reach of agent "+std::to_string(agent)+" at micro ("+std::to_string(ax)+","+std::to_string(ay)+")");
    const uint8_t tier=tool_tier(agent);
    if(tier<stone_required_tool_tier)return fail("gather_stone rejected: stone requires tool tier "+std::to_string(stone_required_tool_tier)+"; agent "+std::to_string(agent)+" has tier "+std::to_string(tier));
    if(a.energy<1)return fail("gather_stone rejected: agent "+std::to_string(agent)+" has no energy");
    const uint16_t yield=uint16_t(1+int(a.core.strength)/40+(tier>=2?1:0));
    const uint16_t take=uint16_t(std::min<int>({int(yield),int(stone_inventory_cap)-int(a.stone)}));
    if(!take)return fail("gather_stone rejected: agent "+std::to_string(agent)+" already carries "+std::to_string(a.stone)+" stone (cap "+std::to_string(stone_inventory_cap)+")");
    a.stone=uint16_t(a.stone+take);
    --a.energy;
    record({tick,uint16_t(EventType::StoneGathered),agent,node->micro_index,int32_t(take),node->micro_index,a.x,a.y,0,0});
    if(diagnostic)diagnostic->clear();
    last_action_error_.clear();
    return true;
}

bool World::fire_brick(Id agent,std::string* diagnostic) {
    auto fail=[&](const std::string& message){last_action_error_=message;if(diagnostic)*diagnostic=message;return false;};
    if(agent>=agents.size()||!agents[agent].active)return fail("fire_brick rejected: agent "+std::to_string(agent)+" is not active");
    Agent& a=agents[agent];
    if(a.fire_timer)return fail("fire_brick rejected: agent "+std::to_string(agent)+" is already firing ("+std::to_string(a.fire_timer)+" ticks left)");
    if(!adjacent_kiln(agent))return fail("fire_brick rejected: agent "+std::to_string(agent)+" is not adjacent to a core.kiln block");
    if(a.clay<clay_per_brick)return fail("fire_brick rejected: agent "+std::to_string(agent)+" has "+std::to_string(a.clay)+" clay, needs "+std::to_string(clay_per_brick));
    if(a.energy<1)return fail("fire_brick rejected: agent "+std::to_string(agent)+" has no energy");
    a.clay=uint16_t(a.clay-clay_per_brick);
    --a.energy;
    a.fire_timer=brick_fire_ticks;
    if(diagnostic)diagnostic->clear();
    last_action_error_.clear();
    return true;
}


// ---------------------------------------------------------------------------
// F5 blueprints and agent construction
// ---------------------------------------------------------------------------
uint32_t World::agent_micro_cell(const Agent& agent) const noexcept {
    return WorldGrid::micro_index(agent.x,agent.y,agent.micro_x,agent.micro_y,width);
}
CityId World::city_of_agent(Id agent) const noexcept {
    if(agent>=agents.size())return invalid_city;
    const Agent& a=agents[agent];
    for(const City& city:cities)
        if(city.active&&city_territory_has(city,a.x,a.y))return city.id;
    return invalid_city;
}
Id World::next_blueprint_cell(const ConstructionSite& site) const noexcept {
    if(site.blueprint>=blueprints_.size())return invalid_id;
    if(site.built.size()!=blueprints_[site.blueprint].cells.size())return invalid_id;
    for(size_t i=0;i<site.built.size();++i)if(!site.built[i])return Id(i);
    return invalid_id;
}
Id World::create_construction_site(Id agent,CityId city,BlueprintId blueprint,std::string* diagnostic) {
    auto fail=[&](const char* message) {
        if(diagnostic){*diagnostic=message;last_action_error_=*diagnostic;}
        return invalid_id;
    };
    if(agent>=agents.size()||!agents[agent].active)return fail("construction site rejected: the builder is not active");
    if(city>=cities.size()||!cities[city].active)return fail("construction site rejected: unknown or inactive city");
    if(blueprint>=blueprints_.size())return fail("construction site rejected: unknown blueprint");
    if(construction_sites.size()>=construction_max_sites)return fail("construction site rejected: site limit reached");
    const Agent& a=agents[agent];
    const Blueprint& plan=blueprints_[blueprint];
    const City& place=cities[city];
    for(uint32_t origin:place.cells) {
        const uint32_t macro=origin/micro_per_macro_area;
        if(macro%width!=a.x||macro/width!=a.y)continue; // F5 sites stay in the builder's macro
        bool fits=true;
        for(const BlueprintCell& cell:plan.cells) {
            const int ux=int(origin%micro_per_macro_axis)+int(cell.dx);
            const int uy=int((origin%micro_per_macro_area)/micro_per_macro_axis)+int(cell.dy);
            if(ux<0||uy<0||ux>=int(micro_per_macro_axis)||uy>=int(micro_per_macro_axis)){fits=false;break;}
            const uint32_t target=macro*micro_per_macro_area+uint32_t(uy)*micro_per_macro_axis+uint32_t(ux);
            if(!std::binary_search(place.cells.begin(),place.cells.end(),target)){fits=false;break;}
            if(grid.micro_at(target).block_count!=0){fits=false;break;}
        }
        if(!fits)continue;
        ConstructionSite site;
        site.id=Id(construction_sites.size());
        site.blueprint=blueprint;
        site.origin_cell=origin;
        site.city=city;
        site.started_tick=tick;
        site.built.assign(plan.cells.size(),0);
        site.built_count=0;
        site.complete=false;
        construction_sites.push_back(std::move(site));
        return construction_sites.back().id;
    }
    return fail("construction site rejected: no free blueprint footprint inside the city in the builder's macro");
}
// F7: a plan's material need is derived from its cell block types — kiln cells
// cost one stone each, every other cell costs one brick. Brick structures keep
// the F5 minimum batch, so a lone brick never starts a hut. Existing incomplete
// sites are only skipped, never destroyed, when the agent cannot pay for them.
bool World::can_afford_blueprint(const Agent& agent,const Blueprint& plan) const noexcept {
    uint32_t bricks=0,stones=0;
    for(const BlueprintCell& cell:plan.cells)
        (kiln_block_type_!=invalid_id&&Id(cell.block_type)==kiln_block_type_?stones:bricks)++;
    if(stones&&uint32_t(agent.stone)<stones)return false;
    if(bricks&&uint32_t(agent.brick)<bricks)return false;
    if(bricks&&uint32_t(agent.brick)<construction_min_bricks)return false;
    return true;
}
bool World::choose_construction_site(Id agent,Id& site_out,std::string* diagnostic) {
    auto fail=[&](const char* message) {
        if(diagnostic){*diagnostic=message;last_action_error_=*diagnostic;}
        return false;
    };
    site_out=invalid_id;
    if(agent>=agents.size()||!agents[agent].active)return fail("choose_construction_site rejected: the agent is not active");
    Agent& a=agents[agent];
    if(a.brick==0&&a.stone==0)return fail("choose_construction_site rejected: no building material (bricks or stone)");
    if(a.energy<construction_min_energy)return fail("choose_construction_site rejected: too little energy to build");
    if(a.destination!=invalid_id)return fail("choose_construction_site rejected: the agent is travelling");
    const CityId city=city_of_agent(agent);
    if(city==invalid_city)return fail("choose_construction_site rejected: the agent is not inside a city");
    const int ax=int(a.x)*int(micro_per_macro_axis)+int(a.micro_x);
    const int ay=int(a.y)*int(micro_per_macro_axis)+int(a.micro_y);
    Id best=invalid_id;
    int best_priority=-1;
    uint64_t best_distance=UINT64_MAX;
    for(const ConstructionSite& site:construction_sites) {
        if(site.complete||site.city!=city||site.blueprint>=blueprints_.size())continue;
        // F7: a builder only continues sites it can pay for right now. An
        // existing site stays buildable with whatever the agent still carries
        // (F5 rule), but a leftover stone kiln site can never trap a brick-only
        // hut builder that has no stone. A world that already has a kiln does
        // not need a second one, so leftover kiln sites are skipped there.
        if(has_kiln_&&site.blueprint==kiln_blueprint_)continue;
        const Id next=next_blueprint_cell(site);
        if(next==invalid_id)continue;
        const Id next_type=Id(blueprints_[site.blueprint].cells[size_t(next)].block_type);
        if(kiln_block_type_!=invalid_id&&next_type==kiln_block_type_?a.stone==0:a.brick==0)continue;
        const uint32_t macro=site.origin_cell/micro_per_macro_area;
        if(macro%width!=a.x||macro/width!=a.y)continue; // local sites only (no macro pathing changes)
        const int gx=int(macro%width)*int(micro_per_macro_axis)+int(site.origin_cell%micro_per_macro_axis);
        const int gy=int(macro/width)*int(micro_per_macro_axis)+
                     int((site.origin_cell%micro_per_macro_area)/micro_per_macro_axis);
        const int64_t dx=int64_t(gx)-int64_t(ax),dy=int64_t(gy)-int64_t(ay);
        const uint64_t distance=uint64_t(dx*dx+dy*dy);
        const int priority=blueprints_[site.blueprint].priority;
        if(priority>best_priority||(priority==best_priority&&
           (distance<best_distance||(distance==best_distance&&(best==invalid_id||site.id<best))))) {
            best=site.id;best_priority=priority;best_distance=distance;
        }
    }
    if(best!=invalid_id){site_out=best;return true;}
    BlueprintId chosen=invalid_blueprint;
    int chosen_priority=-1;
    for(const Blueprint& plan:blueprints_) {
        // F7: the kiln blueprint only matters before the first kiln exists; the
        // bootstrap creates it explicitly, so the generic builder never spends
        // leftover stone on a redundant kiln.
        if(plan.id==kiln_blueprint_&&has_kiln_)continue;
        if(int(plan.priority)>chosen_priority&&can_afford_blueprint(a,plan)){chosen=plan.id;chosen_priority=int(plan.priority);}
    }
    if(chosen==invalid_blueprint) {
        if(blueprints_.empty())return fail("choose_construction_site rejected: no blueprint is registered");
        return fail("choose_construction_site rejected: not enough bricks or stone to start a new structure");
    }
    const Id created=create_construction_site(agent,city,chosen,diagnostic);
    if(created==invalid_id)return false;
    site_out=created;
    return true;
}
bool World::micro_step_towards(Id agent,uint32_t target_cell,std::string* diagnostic) {
    auto fail=[&](const char* message) {
        if(diagnostic){*diagnostic=message;last_action_error_=*diagnostic;}
        return false;
    };
    if(agent>=agents.size()||!agents[agent].active)return fail("micro_step rejected: the agent is not active");
    Agent& a=agents[agent];
    const uint32_t target_macro=target_cell/micro_per_macro_area;
    if(target_macro!=uint32_t(a.y)*width+a.x)return fail("micro_step rejected: the target is in another macro cell");
    const int tx=int(target_cell%micro_per_macro_axis);
    const int ty=int((target_cell%micro_per_macro_area)/micro_per_macro_axis);
    auto step=[&](int sx,int sy)->bool {
        const int nx=int(a.micro_x)+sx,ny=int(a.micro_y)+sy;
        if(nx<0||ny<0||nx>=int(micro_per_macro_axis)||ny>=int(micro_per_macro_axis))return false;
        const uint32_t macro=uint32_t(a.y)*width+a.x;
        const MicroCell& cell=grid.micro_at(macro,uint16_t(nx),uint16_t(ny));
        const int surface=int(micro_surface_height(cell));
        if(surface-int(a.position_height)>int(climb_vertical_reach))return false;
        a.micro_x=uint8_t(nx);a.micro_y=uint8_t(ny);
        a.micro_fx=0.5f;a.micro_fy=0.5f;
        a.position_height=uint8_t(surface);
        begin_visual_leg(a);
        if(a.energy>0)--a.energy;
        return true;
    };
    const int dx=tx-int(a.micro_x),dy=ty-int(a.micro_y);
    const int sx=dx>0?1:(dx<0?-1:0);
    const int sy=dy>0?1:(dy<0?-1:0);
    if(sx&&sy&&step(sx,sy))return true;
    if(sx&&step(sx,0))return true;
    if(sy&&step(0,sy))return true;
    return fail("micro_step rejected: no walkable metre cell toward the blueprint cell");
}
bool World::build_block(Id agent,Id site,std::string* diagnostic) {
    auto fail=[&](const char* message) {
        if(diagnostic){*diagnostic=message;last_action_error_=*diagnostic;}
        return false;
    };
    if(agent>=agents.size()||!agents[agent].active)return fail("build_block rejected: the agent is not active");
    if(site>=construction_sites.size())return fail("build_block rejected: unknown construction site");
    ConstructionSite& place=construction_sites[site];
    if(place.complete)return fail("build_block rejected: the structure is already complete");
    if(place.blueprint>=blueprints_.size())return fail("build_block rejected: the site has an unknown blueprint");
    const Blueprint& plan=blueprints_[place.blueprint];
    const Id cell_index=next_blueprint_cell(place);
    if(cell_index==invalid_id){place.complete=true;return fail("build_block rejected: the site has no remaining cells");}
    const BlueprintCell& cell=plan.cells[cell_index];
    const uint32_t origin_macro=place.origin_cell/micro_per_macro_area;
    const uint16_t omx=uint16_t(origin_macro%width),omy=uint16_t(origin_macro/width);
    Agent& a=agents[agent];
    if(omx!=a.x||omy!=a.y)return fail("build_block rejected: the site is outside the agent's macro cell");
    const int ux=int(place.origin_cell%micro_per_macro_axis)+int(cell.dx);
    const int uy=int((place.origin_cell%micro_per_macro_area)/micro_per_macro_axis)+int(cell.dy);
    if(ux<0||uy<0||ux>=int(micro_per_macro_axis)||uy>=int(micro_per_macro_axis))
        return fail("build_block rejected: the blueprint cell is outside the macro cell");
    const uint32_t target=origin_macro*micro_per_macro_area+uint32_t(uy)*micro_per_macro_axis+uint32_t(ux);
    MicroCell& target_cell=grid.micro_at(target);
    if(int(target_cell.block_count)!=int(cell.dz))
        return fail("build_block rejected: the blueprint cell's stack changed (expected the lower layer to exist)");
    // F7: the material follows the block type — kiln cells consume gathered
    // stone, everything else consumes a fired brick (F5 behaviour).
    const bool stone_cell=(kiln_block_type_!=invalid_id&&Id(cell.block_type)==kiln_block_type_);
    if(stone_cell?a.stone==0:a.brick==0)
        return fail(stone_cell?"build_block rejected: the agent has no stone"
                              :"build_block rejected: the agent has no bricks");
    const uint8_t level=uint8_t(target_cell.base_height+target_cell.block_count+1);
    if(agent_can_place_at(*this,a,omx,omy,uint8_t(ux),uint8_t(uy),level)) {
        if(!place_block(agent,omx,omy,uint8_t(ux),uint8_t(uy),Id(cell.block_type),diagnostic))return false;
        if(stone_cell)--a.stone; else --a.brick;
        place.built[size_t(cell_index)]=1;
        ++place.built_count;
        a.micro_fx=0.5f;a.micro_fy=0.5f;
        // F7: placing from the spot snapped the sub-cell offset; the visual trail
        // starts a new leg from the drawn position.
        begin_visual_leg(a);
        if(place.built_count>=place.built.size()) {
            place.complete=true;
            record({tick,uint16_t(EventType::StructureCompleted),agent,place.id,int32_t(place.blueprint),
                    place.origin_cell,omx,omy,0,0});
        }
        if(diagnostic)diagnostic->clear();
        last_action_error_.clear();
        return true;
    }
    const int adx=std::abs(int(a.micro_x)-ux),ady=std::abs(int(a.micro_y)-uy);
    if(cell.dz>0&&target_cell.block_count==cell.dz&&(adx>0||ady>0)&&adx<=int(block_horizontal_reach)&&
       ady<=int(block_horizontal_reach))
        return climb(agent,omx,omy,uint8_t(ux),uint8_t(uy),diagnostic);
    if(adx==0&&ady==0) {
        // Standing in the target cell but not high enough: step aside to a free
        // neighbour first (falling back to any walkable one), so the next call
        // can climb onto the lower block. Preferring free cells avoids stepping
        // onto an adjacent wall and placing the upper layer without a climb.
        const int dirs[4][2]={{-1,0},{1,0},{0,-1},{0,1}};
        for(int pass=0;pass<2;++pass)for(const auto& direction:dirs) {
            const int nx=ux+direction[0],ny=uy+direction[1];
            if(nx<0||ny<0||nx>=int(micro_per_macro_axis)||ny>=int(micro_per_macro_axis))continue;
            const uint32_t macro=uint32_t(a.y)*width+a.x;
            const MicroCell& neighbor=grid.micro_at(macro,uint16_t(nx),uint16_t(ny));
            if(pass==0&&neighbor.block_count!=0)continue;
            const int surface=int(micro_surface_height(neighbor));
            if(surface-int(a.position_height)>int(climb_vertical_reach))continue;
            a.micro_x=uint8_t(nx);a.micro_y=uint8_t(ny);a.micro_fx=0.5f;a.micro_fy=0.5f;
            a.position_height=uint8_t(surface);
            begin_visual_leg(a);
            if(a.energy>0)--a.energy;
            if(diagnostic)diagnostic->clear();
            return true;
        }
        return fail("build_block rejected: no walkable cell to climb from");
    }
    return micro_step_towards(agent,target,diagnostic);
}

// ---------------------------------------------------------------------------
// F6 autonomous economy: clay -> kiln -> bricks -> hut
// ---------------------------------------------------------------------------
void World::track_kiln_cell(uint32_t micro_index,bool added) {
    const auto it=std::lower_bound(kiln_cells_.begin(),kiln_cells_.end(),micro_index);
    if(added) {
        if(it==kiln_cells_.end()||*it!=micro_index)kiln_cells_.insert(it,micro_index);
    } else if(it!=kiln_cells_.end()&&*it==micro_index) {
        kiln_cells_.erase(it);
    }
    has_kiln_=!kiln_cells_.empty();
}
void World::rebuild_kiln_cells() {
    kiln_cells_.clear();
    if(kiln_block_type_==invalid_id||grid.empty()){has_kiln_=false;return;}
    for(size_t macro=0;macro<grid.macro_count();++macro) {
        const MacroCell& cell=grid.macro_at(uint32_t(macro));
        for(size_t offset=0;offset<micro_per_macro_area;++offset)
            if(micro_top_block(cell.micros[offset])==kiln_block_type_)
                kiln_cells_.push_back(uint32_t(macro*micro_per_macro_area+offset));
    }
    std::sort(kiln_cells_.begin(),kiln_cells_.end());
    has_kiln_=!kiln_cells_.empty();
}
uint32_t World::nearest_kiln_cell(const Agent& agent) const noexcept {
    const int ax=int(agent.x)*int(micro_per_macro_axis)+int(agent.micro_x);
    const int ay=int(agent.y)*int(micro_per_macro_axis)+int(agent.micro_y);
    uint32_t best=UINT32_MAX;
    uint64_t best_distance=UINT64_MAX;
    for(uint32_t cell:kiln_cells_) {
        if(cell>=grid.micro_count())continue;
        if(micro_top_block(grid.micro_at(cell))!=kiln_block_type_)continue;
        const int gx=global_micro_x(grid,cell),gy=global_micro_y(grid,cell);
        const int64_t dx=int64_t(gx)-int64_t(ax),dy=int64_t(gy)-int64_t(ay);
        const uint64_t distance=uint64_t(dx*dx+dy*dy);
        if(distance<best_distance){best_distance=distance;best=cell;}
    }
    return best;
}
bool World::seek_to_cell(Id agent,uint32_t target_cell,std::string* diagnostic) {
    auto fail=[&](const char* message) {
        if(diagnostic){*diagnostic=message;last_action_error_=*diagnostic;}
        return false;
    };
    if(agent>=agents.size()||!agents[agent].active)return fail("seek_to_cell rejected: the agent is not active");
    if(target_cell>=grid.micro_count())return fail("seek_to_cell rejected: target cell out of range");
    Agent& a=agents[agent];
    const uint32_t target_macro=target_cell/micro_per_macro_area;
    const uint16_t tmx=uint16_t(target_macro%width),tmy=uint16_t(target_macro/width);
    if(target_macro==uint32_t(a.y)*width+a.x)return micro_step_towards(agent,target_cell,diagnostic);
    const Id target_region=region_at(tmx,tmy);
    if(target_region==a.location) {
        // Same region, different macro: move one tile toward the target. This is
        // a new, kiln-gated economy mover; the existing movement code and RNG are
        // untouched and golden worlds never enter it.
        const int dx=(int(tmx)>int(a.x))-(int(tmx)<int(a.x));
        const int dy=(int(tmy)>int(a.y))-(int(tmy)<int(a.y));
        const int options[3][2]={{dx,dy},{dx,0},{0,dy}};
        const int rx=int(region_x(a.location))*region_size,ry=int(region_y(a.location))*region_size;
        const int rx1=std::min<int>(width,rx+region_size),ry1=std::min<int>(height,ry+region_size);
        for(const auto& step:options) {
            if(step[0]==0&&step[1]==0)continue;
            const int nx=int(a.x)+step[0],ny=int(a.y)+step[1];
            if(nx<rx||ny<ry||nx>=rx1||ny>=ry1)continue;
            if(terrain_at(uint16_t(nx),uint16_t(ny))==TerrainKind::River)continue;
            a.x=uint16_t(nx);a.y=uint16_t(ny);
            anchor_agent_micro(grid,a,mix64(seed^(uint64_t(agent)<<32)^tick^0x65636f6eULL));
            begin_visual_leg(a);
            if(a.energy>0)--a.energy;
            return true;
        }
        return fail("seek_to_cell rejected: no walkable macro step toward the target");
    }
    const Id next=next_region(a.location,target_region);
    if(next==invalid_id||next==a.location)return fail("seek_to_cell rejected: no region route to the target");
    const Edge* chosen=nullptr;
    for(size_t ei=edge_offsets_[a.location];ei<edge_offsets_[size_t(a.location)+1];++ei)
        if(edges[ei].to==next){chosen=&edges[ei];break;}
    if(!chosen)return fail("seek_to_cell rejected: no edge to the next region");
    if(a.energy<=int(chosen->cost+chosen->hazard))return fail("seek_to_cell rejected: too little energy to travel");
    begin_travel(a,*chosen,*this);
    return true;
}
// F7 economy bootstrap: with a settlement but no kiln, gather stone on mountain
// terrain and build the first core.kiln. Only reached from economy_step, i.e.
// behind the !cities.empty() / !has_kiln_ gate, so golden runs never enter it.
bool World::kiln_bootstrap_step(Id agent,std::string* diagnostic) {
    auto fail=[&](const char* message) {
        // The per-tick AI passes no sink: stay silent there so the hot loop never
        // grows a diagnostic string. CLI/action callers still get the message.
        if(diagnostic){*diagnostic=message;last_action_error_=*diagnostic;}
        return false;
    };
    if(agent>=agents.size()||!agents[agent].active)return fail("kiln bootstrap rejected: the agent is not active");
    Agent& a=agents[agent];
    const uint8_t tier=tool_tier(agent);
    if(tier<stone_required_tool_tier)return fail("kiln bootstrap rejected: stone requires tool tier 1");
    if(a.stone==0) {
        if(stone_nodes.empty())return fail("kiln bootstrap rejected: the world has no stone outcrop (no mountain terrain)");
        const int ax=int(a.x)*int(micro_per_macro_axis)+int(a.micro_x);
        const int ay=int(a.y)*int(micro_per_macro_axis)+int(a.micro_y);
        uint32_t node=UINT32_MAX;
        uint64_t best_distance=UINT64_MAX;
        for(const StoneNode& candidate:stone_nodes) {
            const int gx=global_micro_x(grid,candidate.micro_index),gy=global_micro_y(grid,candidate.micro_index);
            const int64_t dx=int64_t(gx)-int64_t(ax),dy=int64_t(gy)-int64_t(ay);
            const uint64_t distance=uint64_t(dx*dx+dy*dy);
            if(distance<best_distance){best_distance=distance;node=candidate.micro_index;}
        }
        if(node==UINT32_MAX)return fail("kiln bootstrap rejected: no stone outcrop is available");
        const int nx=global_micro_x(grid,node),ny=global_micro_y(grid,node);
        if(std::abs(nx-ax)<=int(block_horizontal_reach)&&std::abs(ny-ay)<=int(block_horizontal_reach)) {
            const bool ok=gather_stone(agent,diagnostic);
            if(ok)a.short_goal=uint8_t(ShortGoal::None);
            return ok;
        }
        a.short_goal=uint8_t(ShortGoal::SeekStone);
        a.goal_target=node;
        return seek_to_cell(agent,node,diagnostic);
    }
    // Carrying stone: finish, or start, a kiln site in this macro.
    Id site=invalid_id;
    const uint32_t macro=uint32_t(a.y)*width+a.x;
    for(const ConstructionSite& candidate:construction_sites) {
        if(candidate.complete||candidate.blueprint!=kiln_blueprint_)continue;
        if(candidate.origin_cell/micro_per_macro_area!=macro)continue;
        site=candidate.id;
        break;
    }
    if(site==invalid_id&&kiln_blueprint_!=invalid_blueprint) {
        const CityId city=city_of_agent(agent);
        if(city!=invalid_city)site=create_construction_site(agent,city,kiln_blueprint_,diagnostic);
    }
    if(site!=invalid_id) {
        a.short_goal=uint8_t(ShortGoal::Build);
        const bool ok=build_block(agent,site,diagnostic);
        if(ok&&a.stone==0)a.short_goal=uint8_t(ShortGoal::None);
        return ok;
    }
    // Not inside the city (or nothing fits here): walk to the nearest city centre
    // macro, reusing the F6 macro-nudge / region-travel machinery.
    CityId best=invalid_city;
    uint64_t best_distance=UINT64_MAX;
    const int ax=int(a.x)*int(micro_per_macro_axis)+int(a.micro_x);
    const int ay=int(a.y)*int(micro_per_macro_axis)+int(a.micro_y);
    for(const City& city:cities) {
        if(!city.active)continue;
        const int cx=int(city.center_macro_x)*int(micro_per_macro_axis)+int(micro_per_macro_axis)/2;
        const int cy=int(city.center_macro_y)*int(micro_per_macro_axis)+int(micro_per_macro_axis)/2;
        const int64_t dx=int64_t(cx)-int64_t(ax),dy=int64_t(cy)-int64_t(ay);
        const uint64_t distance=uint64_t(dx*dx+dy*dy);
        if(distance<best_distance||(distance==best_distance&&city.id<best)){best_distance=distance;best=city.id;}
    }
    if(best==invalid_city)return fail("kiln bootstrap rejected: no active city to build the kiln in");
    const City& city=cities[best];
    if(a.x==city.center_macro_x&&a.y==city.center_macro_y)
        return fail("kiln bootstrap rejected: no free kiln footprint inside the city in the builder's macro");
    a.short_goal=uint8_t(ShortGoal::Build);
    a.goal_target=best;
    const uint32_t target=uint32_t(city.center_macro_y)*width+city.center_macro_x;
    return seek_to_cell(agent,target*micro_per_macro_area+uint32_t(micro_per_macro_area/2),diagnostic);
}
bool World::economy_step(Id agent,std::string* diagnostic) {
    auto fail=[&](const char* message) {
        if(diagnostic){*diagnostic=message;last_action_error_=*diagnostic;}
        return false;
    };
    if(agent>=agents.size()||!agents[agent].active)return fail("economy_step rejected: the agent is not active");
    Agent& a=agents[agent];
    if(a.fire_timer)return false;
    if(a.energy<economy_min_energy)return fail("economy_step rejected: too little energy");
    if(!has_kiln_) {
        // F7 bootstrap. City-less worlds (including the frozen ASCII goldens)
        // return before doing any work; agents already on the clay/brick ladder
        // are never diverted to stone.
        if(cities.empty())return false;
        if(a.brick>0||a.clay>0)return false;
        return kiln_bootstrap_step(agent,diagnostic);
    }
    const int ax=int(a.x)*int(micro_per_macro_axis)+int(a.micro_x);
    const int ay=int(a.y)*int(micro_per_macro_axis)+int(a.micro_y);
    auto distance_to=[&](uint32_t cell) {
        const int gx=global_micro_x(grid,cell),gy=global_micro_y(grid,cell);
        const int64_t dx=int64_t(gx)-int64_t(ax),dy=int64_t(gy)-int64_t(ay);
        return uint64_t(dx*dx+dy*dy);
    };
    // Enough bricks: go back to the city and let the F5 builder take over.
    if(a.brick>=construction_min_bricks) {
        if(agent_in_city(agent)){a.short_goal=uint8_t(ShortGoal::None);return false;}
        CityId best=invalid_city;
        uint64_t best_distance=UINT64_MAX;
        for(const City& city:cities) {
            if(!city.active)continue;
            const int cx=int(city.center_macro_x)*int(micro_per_macro_axis)+int(micro_per_macro_axis)/2;
            const int cy=int(city.center_macro_y)*int(micro_per_macro_axis)+int(micro_per_macro_axis)/2;
            const int64_t dx=int64_t(cx)-int64_t(ax),dy=int64_t(cy)-int64_t(ay);
            const uint64_t distance=uint64_t(dx*dx+dy*dy);
            if(distance<best_distance||(distance==best_distance&&city.id<best)){best_distance=distance;best=city.id;}
        }
        if(best==invalid_city)return fail("economy_step rejected: no active city to build in");
        a.short_goal=uint8_t(ShortGoal::Build);
        a.goal_target=best;
        const uint32_t target=uint32_t(cities[best].center_macro_y)*width+cities[best].center_macro_x;
        return seek_to_cell(agent,target*micro_per_macro_area+uint32_t(micro_per_macro_area/2),diagnostic);
    }
    // With clay in hand, find the kiln and fire a brick.
    if(a.clay>=clay_per_brick) {
        const uint32_t kiln=nearest_kiln_cell(a);
        if(kiln==UINT32_MAX)return fail("economy_step rejected: no kiln cell is available");
        const int kx=global_micro_x(grid,kiln),ky=global_micro_y(grid,kiln);
        if(std::abs(kx-ax)<=int(block_horizontal_reach)&&std::abs(ky-ay)<=int(block_horizontal_reach)) {
            const bool ok=fire_brick(agent,diagnostic);
            if(ok)a.short_goal=uint8_t(ShortGoal::None);
            return ok;
        }
        a.short_goal=uint8_t(ShortGoal::SeekKiln);
        a.goal_target=kiln;
        return seek_to_cell(agent,kiln,diagnostic);
    }
    if(a.brick>=economy_target_bricks){a.short_goal=uint8_t(ShortGoal::None);return false;}
    // Otherwise gather clay from the nearest deposit.
    if(tool_tier(agent)<clay_required_tool_tier)return fail("economy_step rejected: no tier-1 tool for clay");
    uint32_t node=UINT32_MAX;
    uint64_t best_distance=UINT64_MAX;
    for(const ClayNode& candidate:clay_nodes) {
        if(candidate.amount==0)continue;
        const uint64_t distance=distance_to(candidate.micro_index);
        if(distance<best_distance){best_distance=distance;node=candidate.micro_index;}
    }
    if(node==UINT32_MAX)return fail("economy_step rejected: no clay deposit remains");
    const int nx=global_micro_x(grid,node),ny=global_micro_y(grid,node);
    if(std::abs(nx-ax)<=int(block_horizontal_reach)&&std::abs(ny-ay)<=int(block_horizontal_reach)) {
        const bool ok=gather_clay(agent,diagnostic);
        if(ok)a.short_goal=uint8_t(ShortGoal::None);
        return ok;
    }
    a.short_goal=uint8_t(ShortGoal::SeekClay);
    a.goal_target=node;
    return seek_to_cell(agent,node,diagnostic);
}

// ---------------------------------------------------------------------------
// F6 dialogue: patroll loader and effect dispatcher
// ---------------------------------------------------------------------------
namespace {
ShortGoal short_goal_from_name(std::string_view name) noexcept {
    if(name=="seek_clay")return ShortGoal::SeekClay;
    if(name=="seek_kiln")return ShortGoal::SeekKiln;
    if(name=="seek_stone")return ShortGoal::SeekStone;
    if(name=="build")return ShortGoal::Build;
    if(name=="preach")return ShortGoal::Preach;
    return ShortGoal::None;
}
int json_integer(const JsonValue* value,int fallback) {
    return value&&value->type==JsonValue::Type::Number?int(value->number):fallback;
}
}
bool World::load_patroll_directory(const std::filesystem::path& directory,std::string* error) {
    dialogue_fragments_.clear();
    data_errors_.clear();
    std::error_code ec;
    if(!std::filesystem::exists(directory,ec)) {
        // The corpus is optional in this build; a missing folder is a silent
        // no-op so tests and ordinary runs do not depend on generated data.
        if(error)error->clear();
        return true;
    }
    if(!std::filesystem::is_directory(directory,ec)) {
        if(error)*error="patroll path is not a directory: "+directory.string();
        return false;
    }
    std::vector<std::filesystem::path> files;
    for(std::filesystem::directory_iterator it(directory,ec),end;it!=end;it.increment(ec)) {
        if(ec)break;
        const auto& path=it->path();
        if(it->is_regular_file(ec)&&path.extension()==".json")files.push_back(path);
    }
    if(ec){if(error)*error="cannot read patroll directory: "+ec.message();return false;}
    std::sort(files.begin(),files.end());
    for(const auto& path:files) {
        std::ifstream in(path,std::ios::binary);
        if(!in){data_errors_.push_back(path.filename().string()+": cannot open patroll fragment");continue;}
        const std::string text((std::istreambuf_iterator<char>(in)),std::istreambuf_iterator<char>());
        JsonValue root;
        std::string parse_error;
        if(!parse_json(text,root,parse_error)||root.type!=JsonValue::Type::Object) {
            data_errors_.push_back(path.filename().string()+": "+(parse_error.empty()?std::string("root is not an object"):parse_error));
            continue;
        }
        DialogueFragment fragment;
        const JsonValue* category=root.find("category");
        if(category&&category->type==JsonValue::Type::String)fragment.category=category->text;
        if(fragment.category.empty())fragment.category="misc";
        const JsonValue* slots=root.find("template_slots");
        if(!slots||slots->type!=JsonValue::Type::Array||slots->array.empty()) {
            data_errors_.push_back(path.filename().string()+": template_slots must be a non-empty array");
            continue;
        }
        bool slots_ok=true;
        for(const JsonValue& slot:slots->array) {
            if(slot.type!=JsonValue::Type::String){slots_ok=false;break;}
            fragment.templates.push_back(slot.text);
        }
        if(!slots_ok){data_errors_.push_back(path.filename().string()+": template_slots must contain only strings");continue;}
        if(const JsonValue* when=root.find("when_conditions")) {
            if(when->type==JsonValue::Type::Object) {
                if(const JsonValue* v=when->find("city"))if(v->type==JsonValue::Type::Bool)fragment.conditions.require_city=v->boolean;
                if(const JsonValue* v=when->find("min_trust"))fragment.conditions.min_trust=int16_t(json_integer(v,-100));
                if(const JsonValue* v=when->find("max_trust"))fragment.conditions.max_trust=int16_t(json_integer(v,100));
                if(const JsonValue* v=when->find("min_devotion"))fragment.conditions.min_devotion=uint8_t(std::clamp(json_integer(v,0),0,100));
                if(const JsonValue* v=when->find("max_doubt"))fragment.conditions.max_doubt=uint8_t(std::clamp(json_integer(v,100),0,100));
                if(const JsonValue* v=when->find("faith")) {
                    if(v->type==JsonValue::Type::String&&v->text!="any") {
                        bool found=false;
                        for(const Faith& faith:faiths_)if(faith.name==v->text){fragment.conditions.faith=uint8_t(faith.id);found=true;break;}
                        if(!found)data_errors_.push_back(path.filename().string()+": unknown faith '"+v->text+"' in when_conditions (treated as any)");
                    }
                }
            }
        }
        if(const JsonValue* effects=root.find("effects")) {
            if(effects->type==JsonValue::Type::Array) {
                for(const JsonValue& entry:effects->array) {
                    if(entry.type!=JsonValue::Type::Object){data_errors_.push_back(path.filename().string()+": effect is not an object");continue;}
                    const JsonValue* kind=entry.find("kind");
                    if(!kind||kind->type!=JsonValue::Type::String){data_errors_.push_back(path.filename().string()+": effect without a kind");continue;}
                    DialogueEffect effect;
                    if(kind->text=="relationship") {
                        effect.kind=DialogueEffectKind::Relationship;
                        effect.trust=int16_t(json_integer(entry.find("trust"),0));
                        effect.grudge=int16_t(json_integer(entry.find("grudge"),0));
                        effect.affinity=int16_t(json_integer(entry.find("affinity"),0));
                    } else if(kind->text=="belief") {
                        effect.kind=DialogueEffectKind::Belief;
                        if(const JsonValue* faith=entry.find("faith"))
                            if(faith->type==JsonValue::Type::String)for(const Faith& candidate:faiths_)if(candidate.name==faith->text){effect.faith=uint8_t(candidate.id);break;}
                        effect.devotion=uint8_t(std::clamp(json_integer(entry.find("devotion"),0),0,100));
                        effect.doubt=uint8_t(std::clamp(json_integer(entry.find("doubt"),0),0,100));
                    } else if(kind->text=="goal"||kind->text=="action") {
                        effect.kind=kind->text=="goal"?DialogueEffectKind::Goal:DialogueEffectKind::Action;
                        const JsonValue* target=kind->text=="goal"?entry.find("goal"):entry.find("action");
                        effect.goal=uint8_t(target&&target->type==JsonValue::Type::String?short_goal_from_name(target->text):ShortGoal::None);
                    } else {
                        data_errors_.push_back(path.filename().string()+": unknown effect kind '"+kind->text+"'");
                        continue;
                    }
                    fragment.effects.push_back(effect);
                }
            }
        }
        fragment.id=Id(dialogue_fragments_.size());
        dialogue_fragments_.push_back(std::move(fragment));
    }
    if(error)error->clear();
    return true;
}
bool World::run_dialogue(Id agent,std::string* diagnostic) {
    auto fail=[&](const char* message) {
        if(diagnostic){*diagnostic=message;last_action_error_=*diagnostic;}
        return false;
    };
    if(agent>=agents.size()||!agents[agent].active)return fail("run_dialogue rejected: the agent is not active");
    if(dialogue_fragments_.empty())return fail("run_dialogue rejected: no patroll fragments are loaded");
    Agent& speaker=agents[agent];
    if(speaker.destination!=invalid_id)return fail("run_dialogue rejected: the agent is travelling");
    if(speaker.dialogue_cooldown)return fail("run_dialogue rejected: the agent is resting from a conversation");
    Id partner=invalid_id;
    int best_score=INT_MIN;
    int partner_trust=0;
    for(const Relationship& relation:speaker.relations) {
        const Id peer=relation.peer;
        if(peer>=agents.size()||peer==agent||!agents[peer].active)continue;
        if(agents[peer].location!=speaker.location)continue;
        const int score=int(relation.affinity)*2+int(relation.trust)-int(relation.grudge);
        if(score>best_score||(score==best_score&&(partner==invalid_id||peer<partner))) {
            best_score=score;partner=peer;partner_trust=relation.trust;
        }
    }
    if(partner==invalid_id) {
        // Stranger fallback: deterministic pick among other agents in the region.
        size_t candidates=0;
        for(Id other:active_ids_)if(other!=agent&&agents[other].active&&agents[other].location==speaker.location)++candidates;
        if(candidates) {
            const uint64_t hash=mix64(seed^(uint64_t(agent)<<32)^tick^0x737472616e6765ULL);
            size_t pick=size_t(hash%candidates);
            for(Id other:active_ids_)if(other!=agent&&agents[other].active&&agents[other].location==speaker.location) {
                if(pick--==0){partner=other;break;}
            }
        }
    }
    if(partner==invalid_id)return fail("run_dialogue rejected: no partner is available in the region");
    Agent& listener=agents[partner];
    size_t matches=0;
    for(const DialogueFragment& fragment:dialogue_fragments_) {
        const DialogueConditions& condition=fragment.conditions;
        if(condition.require_city&&!agent_in_city(agent))continue;
        if(partner_trust<condition.min_trust||partner_trust>condition.max_trust)continue;
        if(condition.faith!=255&&speaker.faith!=condition.faith)continue;
        if(speaker.faith_devotion<condition.min_devotion||speaker.faith_doubt>condition.max_doubt)continue;
        ++matches;
    }
    if(!matches)return fail("run_dialogue rejected: no fragment matches the current state");
    const uint64_t hash=mix64(seed^(uint64_t(agent)<<32)^(uint64_t(partner)<<16)^tick^0x6469616cULL);
    const size_t wanted=size_t(hash%matches);
    const DialogueFragment* chosen=nullptr;
    size_t seen=0,chosen_index=0;
    for(size_t i=0;i<dialogue_fragments_.size();++i) {
        const DialogueFragment& fragment=dialogue_fragments_[i];
        const DialogueConditions& condition=fragment.conditions;
        if(condition.require_city&&!agent_in_city(agent))continue;
        if(partner_trust<condition.min_trust||partner_trust>condition.max_trust)continue;
        if(condition.faith!=255&&speaker.faith!=condition.faith)continue;
        if(speaker.faith_devotion<condition.min_devotion||speaker.faith_doubt>condition.max_doubt)continue;
        if(seen++==wanted){chosen=&fragment;chosen_index=i;break;}
    }
    if(!chosen)return fail("run_dialogue rejected: the chosen fragment vanished");
    for(const DialogueEffect& effect:chosen->effects) {
        switch(effect.kind) {
            case DialogueEffectKind::Relationship:
                add_relation(speaker,partner,effect.trust,effect.grudge,effect.affinity);
                add_relation(listener,agent,effect.trust,effect.grudge,effect.affinity);
                break;
            case DialogueEffectKind::Belief:
                if(effect.faith!=255&&size_t(effect.faith)<faiths_.size())listener.faith=effect.faith;
                listener.faith_devotion=uint8_t(std::min<int>(100,int(listener.faith_devotion)+effect.devotion));
                listener.faith_doubt=uint8_t(std::min<int>(100,int(listener.faith_doubt)+effect.doubt));
                break;
            case DialogueEffectKind::Goal:
                listener.short_goal=effect.goal;
                listener.goal_target=agent;
                break;
            case DialogueEffectKind::Action:
                speaker.short_goal=effect.goal;
                speaker.goal_target=partner;
                break;
            default:break;
        }
    }
    const size_t variant=chosen->templates.empty()?0:size_t((hash>>16)%chosen->templates.size());
    speaker.dialogue_partner=partner;
    speaker.dialogue_cooldown=dialogue_cooldown_ticks;
    listener.dialogue_partner=agent;
    listener.dialogue_cooldown=uint16_t(dialogue_cooldown_ticks/2);
    record({tick,uint16_t(EventType::Dialogue),agent,partner,int32_t(chosen_index),speaker.location,
            speaker.x,speaker.y,int8_t(variant),0});
    if(diagnostic)diagnostic->clear();
    return true;
}

// ---------------------------------------------------------------------------
// F6 faith, visions and conversion
// ---------------------------------------------------------------------------
void World::register_builtin_faiths() {
    faiths_.clear();
    faiths_.push_back({FaithId(0),"core.grove","the old bush by the ford",FaithObjectKind::Bush,
                       "the grove remembers every hand that tended it"});
    faiths_.push_back({FaithId(1),"core.river","the river",FaithObjectKind::Abstract,
                       "what is given returns with the flood"});
    faiths_.push_back({FaithId(2),"core.hearth","the ancestors at the hearth",FaithObjectKind::Abstract,
                       "the fire keeps the names of the dead"});
    for(size_t i=0;i<faiths_.size();++i)faiths_[i].id=FaithId(i);
}
const Faith* World::faith(FaithId id) const noexcept {
    return id<faiths_.size()?&faiths_[id]:nullptr;
}
const DialogueFragment* World::dialogue_fragment(Id id) const noexcept {
    return id<dialogue_fragments_.size()?&dialogue_fragments_[id]:nullptr;
}
bool World::agent_in_city(Id agent) const noexcept {
    return city_of_agent(agent)!=invalid_city;
}
void World::assign_initial_faith(Agent& agent,uint64_t salt) const noexcept {
    if(faiths_.empty()){agent.faith=255;agent.faith_devotion=0;agent.faith_doubt=0;return;}
    const uint64_t h=mix64(salt^0x6661697468ULL);
    agent.faith=uint8_t(faiths_[size_t(h%faiths_.size())].id);
    agent.faith_devotion=uint8_t(25+(h>>8)%56); // 25..80
    agent.faith_doubt=uint8_t((h>>20)%31);      // 0..30
}
void World::inherit_faith(Agent& child,const Agent& parent_a,const Agent& parent_b,uint64_t salt) const noexcept {
    const bool a_valid=parent_a.faith!=255&&size_t(parent_a.faith)<faiths_.size();
    const bool b_valid=parent_b.faith!=255&&size_t(parent_b.faith)<faiths_.size();
    if(!a_valid&&!b_valid){child.faith=255;child.faith_devotion=0;child.faith_doubt=0;return;}
    const uint64_t h=mix64(salt^0x696e6865726974ULL);
    const Agent* chosen=nullptr;
    if(a_valid&&b_valid) {
        if(parent_a.faith_devotion>parent_b.faith_devotion)chosen=&parent_a;
        else if(parent_b.faith_devotion>parent_a.faith_devotion)chosen=&parent_b;
        else chosen=parent_a.faith<=parent_b.faith?&parent_a:&parent_b;
    } else chosen=a_valid?&parent_a:&parent_b;
    const Agent& other=(chosen==&parent_a)?parent_b:parent_a;
    child.faith=chosen->faith;
    const int base=(int(chosen->faith_devotion)+(other.faith!=255?int(other.faith_devotion):int(chosen->faith_devotion)))/2;
    child.faith_devotion=uint8_t(std::clamp(base+int((h>>8)%21)-10,5,100));
    const int doubt=(int(chosen->faith_doubt)+int(other.faith_doubt))/2;
    child.faith_doubt=uint8_t(std::clamp(doubt+int((h>>20)%11)-5,0,100));
}
bool World::receive_vision(Id agent,FaithId source,std::string* diagnostic) {
    auto fail=[&](const char* message) {
        if(diagnostic){*diagnostic=message;last_action_error_=*diagnostic;}
        return false;
    };
    if(agent>=agents.size()||!agents[agent].active)return fail("receive_vision rejected: the agent is not active");
    if(faiths_.empty())return fail("receive_vision rejected: no faith is registered");
    Agent& a=agents[agent];
    const uint64_t h=mix64(seed^(uint64_t(agent)<<32)^tick^0x766973696f6eULL^uint64_t(source));
    if(source==invalid_faith) {
        if(a.faith!=255&&size_t(a.faith)<faiths_.size()&&(h&3))source=a.faith;
        else source=faiths_[size_t((h>>2)%faiths_.size())].id;
    }
    if(source>=faiths_.size())return fail("receive_vision rejected: unknown faith id");
    // Content anchor: a real relationship if there is one, else a same-location
    // peer chosen deterministically, else the city mayor.
    Id related=invalid_id;
    int best_affinity=INT_MIN;
    for(const Relationship& relation:a.relations) {
        if(relation.peer>=agents.size()||!agents[relation.peer].active)continue;
        if(relation.affinity>best_affinity||(relation.affinity==best_affinity&&relation.peer<related)) {
            best_affinity=relation.affinity;related=relation.peer;
        }
    }
    if(related==invalid_id) {
        size_t peers=0;
        for(Id other:active_ids_)if(other!=agent&&agents[other].active&&agents[other].location==a.location)++peers;
        if(peers) {
            size_t pick=size_t((h>>4)%peers);
            for(Id other:active_ids_)if(other!=agent&&agents[other].active&&agents[other].location==a.location) {
                if(pick--==0){related=other;break;}
            }
        }
    }
    if(related==invalid_id) {
        const CityId city=city_of_agent(agent);
        if(city!=invalid_city)related=cities[city].mayor;
    }
    if(a.faith!=uint8_t(source)) {
        const bool nonbeliever=a.faith==255||size_t(a.faith)>=faiths_.size();
        const bool doubter=!nonbeliever&&a.faith_doubt>=conversion_doubt_threshold;
        if(nonbeliever||(doubter&&(h&1))) {
            const uint8_t old=a.faith;
            a.faith=uint8_t(source);
            a.faith_devotion=uint8_t(40+(h>>8)%41);
            a.faith_doubt=uint8_t((h>>20)%21);
            record({tick,uint16_t(EventType::FaithChanged),agent,related,int32_t(source),old,a.x,a.y,0,0});
        } else {
            a.faith_doubt=uint8_t(std::min<int>(100,int(a.faith_doubt)+5+int((h>>8)%16)));
        }
    } else {
        if(h&1) a.faith_devotion=uint8_t(std::min<int>(100,int(a.faith_devotion)+3+int((h>>8)%10)));
        else a.faith_doubt=uint8_t(std::min<int>(100,int(a.faith_doubt)+3+int((h>>8)%10)));
    }
    record({tick,uint16_t(EventType::Vision),agent,related,int32_t(source),a.location,a.x,a.y,0,0});
    if(diagnostic)diagnostic->clear();
    return true;
}

std::string agent_name(uint64_t seed,Id id) { return agent_name(seed,id,1); }
std::string agent_name(uint64_t seed,Id id,uint32_t generation) {
    const uint64_t a=mix64(seed^(uint64_t(id)*0x9e3779b97f4a7c15ULL)^(uint64_t(generation)*0xd1b54a32d192ed03ULL));
    const uint64_t b=mix64(a^0xd1b54a32d192ed03ULL);
    std::string result=first_syllables[a%first_syllables.size()]; result+=last_syllables[(a>>16)%last_syllables.size()];
    result+=' '; result+=family_syllables[b%family_syllables.size()]; result+=last_syllables[(b>>20)%last_syllables.size()]; result+=" #"; result+=std::to_string(id); result+='.'; result+=std::to_string(generation);
    return result;
}
std::string location_name(uint64_t seed,Id id) {
    const uint64_t h=mix64(seed+uint64_t(id)*0x632be59bd9b4e019ULL);
    std::string result=family_syllables[h%family_syllables.size()]; result+=place_ends[(h>>12)%place_ends.size()]; result+=" "; result+=std::to_string(id); return result;
}
std::string faction_name(uint64_t seed,Id id) {
    constexpr std::array<const char*,8> types={"Circle","Guild","Wardens","Company","Kin","Compact","Keepers","League"};
    return std::string(family_syllables[mix64(seed^id)%family_syllables.size()])+" "+types[mix64(seed+id)%types.size()]+" "+std::to_string(id);
}
std::string city_name(uint64_t seed,CityId id) {
    const uint64_t h=mix64(seed^0x63697479ULL^(uint64_t(id)*0x9e3779b97f4a7c15ULL));
    std::string result=family_syllables[h%family_syllables.size()]; result+=place_ends[(h>>12)%place_ends.size()];
    result+=" City "; result+=std::to_string(id); return result;
}
std::string resource_name(ResourceKind kind) {
    switch(kind) { case ResourceKind::Food:return "food"; case ResourceKind::Ore:return "ore"; case ResourceKind::Timber:return "timber"; case ResourceKind::Herbs:return "herbs"; default:return "unknown"; }
}
std::string_view item_name(ItemKind kind) noexcept {
    constexpr std::array<std::string_view,item_kind_count> names={"tool","weapon","armor","medicine","rations"};
    const size_t i=size_t(kind);return i<names.size()?names[i]:"unknown item";
}

void World::record(Event event) noexcept {
    if(event.actor<agents.size()&&agents[event.actor].generation)event.actor_generation=agents[event.actor].generation;
    Id subject_agent=invalid_id,other_agent=invalid_id;
    switch(EventType(event.type)) {
        case EventType::Share: case EventType::Trade: case EventType::Theft: case EventType::Conflict: case EventType::Kill: case EventType::Death: case EventType::Birth:
            subject_agent=event.subject; break;
        default: break;
    }
    switch(EventType(event.type)) {
        case EventType::MemoryTransfer: case EventType::FactionFormed: case EventType::LeaderChanged: case EventType::FactionAttack: case EventType::Defection:
            if(event.value>=0)other_agent=Id(event.value); break;
        case EventType::Birth: if(event.value>=0)other_agent=Id(event.value); break;
        default: break;
    }
    if(subject_agent<agents.size())event.subject_generation=agents[subject_agent].generation;
    if(other_agent<agents.size())event.other_generation=agents[other_agent].generation;
    chronicle.push(event);
    switch(EventType(event.type)){
        case EventType::FactionFormed:case EventType::FactionDestroyed:case EventType::FactionAttack:case EventType::FactionCrisis:case EventType::FactionDecree:case EventType::Propaganda:case EventType::Migration:case EventType::Defection:case EventType::LeaderChanged:case EventType::Birth:case EventType::Death:case EventType::Kill:case EventType::Theft:case EventType::Trade:case EventType::Shortage:case EventType::Craft:case EventType::TerritoryChanged:case EventType::SettlementFounded:case EventType::SettlementGrew:case EventType::SettlementAbandoned:case EventType::CityFormed:case EventType::CityAbandoned:case EventType::SuburbFormed:case EventType::SuburbAbandoned:case EventType::MayorChanged:case EventType::Vision:case EventType::FaithChanged:lore.push(event);break;
        default:break;
    }
}

void World::initialize(uint64_t s,uint32_t n,uint16_t world_width,uint16_t world_height) {
    width=std::max<uint16_t>(world_width,8); height=std::max<uint16_t>(world_height,8);
    seed=s; tick=0; region_cols=uint16_t((width+region_size-1)/region_size); region_rows=uint16_t((height+region_size-1)/region_size);
    const uint64_t requested_regions=uint64_t(region_cols)*region_rows;
    if(requested_regions>max_regions) throw std::invalid_argument("world creates too many regions (maximum 65,536)");
    if(uint64_t(width)*uint64_t(height)*micro_per_macro_area>max_micro_cells) throw std::invalid_argument("world micro grid too large: "+std::to_string(width)+"x"+std::to_string(height)+" macro cells need "+std::to_string(uint64_t(width)*uint64_t(height)*micro_per_macro_area)+" micro cells, limit is "+std::to_string(max_micro_cells));
    locations.clear(); edges.clear(); agents.clear(); factions.clear(); chronicle=EventLog{};lore=EventLog{}; terrain.assign(size_t(width)*height,TerrainKind::Plains);presence_history=std::make_unique<PresenceRecord[]>(presence_history_capacity);presence_begin=presence_count=0;presence_dropped=0;
    active_ids_.clear(); free_slots_.clear(); newly_dead_.clear(); territory_presence_.clear();
    cities.clear(); suburbs.clear(); city_candidates_.clear(); clay_nodes.clear(); stone_nodes.clear(); dirty_cells_.clear(); city_rescan_pending_=false;
    construction_sites.clear(); policies_.clear(); policy_names_.clear(); kiln_block_type_=invalid_id; brick_block_type_=invalid_id;
    faiths_.clear(); dialogue_fragments_.clear(); data_errors_.clear(); kiln_cells_.clear(); has_kiln_=false;
    mod_errors_.clear(); components_.clear(); actions_.clear(); mod_enabled_.clear();
    register_builtin_content(); last_action_error_.clear();
    max_agent_slots_=std::max<size_t>(size_t(n),std::min<size_t>(1000000,std::max<size_t>(64,size_t(n)+size_t(n)/4+size_t(requested_regions)/16)));
    const size_t region_count=size_t(region_cols)*region_rows;
    territory_presence_.resize(32*region_count);region_residents_.resize(region_count);region_x_sum_.resize(region_count);region_y_sum_.resize(region_count);
    contact_counts_.resize(region_count);contact_offsets_.resize(region_count+1);contact_cursor_.resize(region_count);contact_local_.resize(max_agent_slots_);contact_ids_.resize(max_agent_slots_);
    locations.reserve(region_count); agents.reserve(max_agent_slots_); active_ids_.reserve(max_agent_slots_); free_slots_.reserve(max_agent_slots_); newly_dead_.reserve(max_agent_slots_); edges.reserve(region_count*4); factions.reserve(32);
    for(Id i=0;i<region_count;++i){Location l{};l.x=int32_t(i%region_cols);l.y=int32_t(i/region_cols);l.faction_owner=invalid_id;l.settlement_x=uint16_t(std::min<int>(width-1,int(l.x)*region_size+region_size/2));l.settlement_y=uint16_t(std::min<int>(height-1,int(l.y)*region_size+region_size/2));locations.push_back(l);}
    for(int y=0;y<height;++y)for(int x=0;x<width;++x){
        const uint32_t elev=fbm(s,x,y,0x454c45564154494fULL),moist=fbm(s^0x6d6f697374ULL,x,y,0x4d4f495354555245ULL);
        const uint32_t ridge=65535U-uint32_t(std::abs(int(noise2(s,x,y,48,0x524944474553ULL))-32768)*2);
        const int river_center=int(width/2)+int((int64_t(noise1(s,y,64,0x5249564552ULL))-32768)*int(width/3)/65535);
        const int river_width=std::max(1,int(width)/160);
        const bool river=std::abs(x-river_center)<=river_width;
        TerrainKind kind=TerrainKind::Plains;
        if(river){kind=(y%region_size)==region_size/2?TerrainKind::Ford:TerrainKind::River;}
        else if((elev>47000U)||(ridge>56500U&&elev>39000U))kind=TerrainKind::Mountain;
        else if(moist>40500U&&elev<52000U)kind=TerrainKind::Forest;
        else {const uint32_t patch=noise2(s,x,y,7,0x4445504f534954ULL);if(elev>43000U&&patch>60000U)kind=TerrainKind::OreVein;else if(moist>35000U&&patch>59000U)kind=TerrainKind::HerbGrove;}
        terrain[size_t(y)*width+x]=kind;Location& region=locations[region_at(uint16_t(x),uint16_t(y))];region.river_nearby|=river;
    }
    // Micro layer is generated from the settled macro terrain with the separate
    // WorldMicro stream, so macro terrain, regions, and agents are unaffected.
    build_micro_grid(grid,s,width,height,terrain);
    // F4: deterministic clay deposits (pure function of seed/terrain/micros) and
    // the reusable city-detection scratch. None of this consumes RNG state.
    clay_nodes.reserve(clay_node_limit);
    cities.reserve(city_max_cities); suburbs.reserve(city_max_suburbs); city_candidates_.reserve(city_max_candidates);
    construction_sites.reserve(construction_max_sites);
    dirty_cells_.clear(); dirty_cells_.reserve(city_dirty_capacity);
    dirty_bits_.assign((grid.micro_count()+63)/64,0);
    city_scan_bits_.assign((grid.micro_count()+63)/64,0);
    city_flood_marks_.assign(city_bbox_max_cells,0);
    city_scan_queue_.reserve(city_scan_max_cells); city_component_.reserve(city_scan_max_cells);
    city_interior_.reserve(city_bbox_max_cells); city_flood_queue_.reserve(city_bbox_max_cells);
    build_clay_nodes();
    // F7: deterministic stone outcrops on mountain macros (derived, unpersisted).
    stone_nodes.reserve(stone_node_limit);
    build_stone_nodes();
    for(Id i=0;i<region_count;++i){Location& l=locations[i];std::array<uint16_t,7> local{};const int x0=int(region_x(i))*region_size,y0=int(region_y(i))*region_size,x1=std::min<int>(width,x0+region_size),y1=std::min<int>(height,y0+region_size);for(int y=y0;y<y1;++y)for(int x=x0;x<x1;++x)++local[size_t(terrain[size_t(y)*width+x])];size_t dominant=0;for(size_t k=1;k<local.size();++k)if(local[k]>local[dominant])dominant=k;l.biome=TerrainKind(dominant);l.specialty=l.biome==TerrainKind::Mountain||l.biome==TerrainKind::OreVein?uint8_t(ResourceKind::Ore):(l.biome==TerrainKind::Forest?uint8_t(ResourceKind::Timber):(l.biome==TerrainKind::HerbGrove?uint8_t(ResourceKind::Herbs):uint8_t((mix64(s+i)>>16)%resource_kind_count)));
        const uint64_t h=mix64(s^uint64_t(i)*0xd1b54a32d192ed03ULL);for(size_t k=0;k<resource_kind_count;++k){const uint32_t base=k==size_t(ResourceKind::Food)?700U:(k==l.specialty?800U:180U);l.resources[k]=base+uint32_t((h>>(k*7))%400U);l.regen[k]=uint16_t(k==size_t(ResourceKind::Food)?12U+(h%5):k==size_t(ResourceKind::Ore)?(l.biome==TerrainKind::Mountain||l.biome==TerrainKind::OreVein?4U:1U):k==size_t(ResourceKind::Timber)?(l.biome==TerrainKind::Forest?5U:1U):(l.biome==TerrainKind::HerbGrove?4U:2U));}if(l.river_nearby){++l.regen[size_t(ResourceKind::Food)];++l.regen[size_t(ResourceKind::Herbs)];}}
    for(Id i=0;i<region_count;++i){const uint16_t x=region_x(i),y=region_y(i);if(x+1<region_cols){const uint16_t row_height=uint16_t(std::min<int>(region_size,height-y*region_size));const uint16_t crossing=uint16_t(std::min<int>(8,row_height-1));edges.push_back({i,Id(i+1),uint16_t(1+(i%3)),24,uint16_t(locations[i].biome==TerrainKind::Mountain?3:0),crossing});}if(y+1<region_rows){const uint16_t crossing=0;edges.push_back({i,Id(i+region_cols),uint16_t(2+(i%2)),24,uint16_t(locations[i].biome==TerrainKind::Mountain?3:0),crossing});}}
    const size_t forward=edges.size(); for(size_t i=0;i<forward;++i){const Edge e=edges[i];edges.push_back({e.to,e.from,e.cost,e.capacity,e.hazard,e.crossing});}
    std::sort(edges.begin(),edges.end(),[](const Edge&a,const Edge&b){return a.from<b.from||(a.from==b.from&&a.to<b.to);});
    edge_offsets_.assign(region_count+1,0);for(const auto&e:edges)++edge_offsets_[size_t(e.from)+1];for(size_t i=1;i<edge_offsets_.size();++i)edge_offsets_[i]+=edge_offsets_[i-1];
    const size_t hub_count=std::min({size_t(16),locations.size(),std::max<size_t>(1,(size_t(n)+31)/32)});std::vector<Id> spawn_hubs;spawn_hubs.reserve(hub_count);
    for(size_t h=0;h<hub_count;++h){Id candidate=Id(mix64(s^uint64_t(h)*0xd1b54a32d192ed03ULL)%locations.size());while(std::find(spawn_hubs.begin(),spawn_hubs.end(),candidate)!=spawn_hubs.end())candidate=Id((candidate+1)%locations.size());spawn_hubs.push_back(candidate);}
    for(uint32_t i=0;i<n;++i){Agent a{};const uint64_t h=mix64(s+uint64_t(i)*0x9e3779b97f4a7c15ULL);a.location=spawn_hubs[i%hub_count];a.rng=mix64(s^(uint64_t(i)<<1));const int x0=int(region_x(a.location))*region_size,y0=int(region_y(a.location))*region_size;a.x=uint16_t(x0+(h>>8)%std::max<int>(1,std::min<int>(region_size,width-x0)));a.y=uint16_t(y0+(h>>20)%std::max<int>(1,std::min<int>(region_size,height-y0)));a.energy=70+int32_t((h>>32)%36);a.age=uint16_t(18+(h>>40)%48);a.core={uint8_t(25+(h>>48)%51),uint8_t(25+(h>>16)%51),uint8_t(25+(h>>24)%51),uint8_t(25+(h>>32)%51),uint8_t(25+(h>>40)%51)};a.traits={uint8_t(h%101),uint8_t((h>>7)%101),uint8_t((h>>14)%101),uint8_t((h>>21)%101),uint8_t((h>>28)%101)};for(auto&r:a.relations)r.peer=invalid_id;anchor_agent_micro(grid,a,mix64(h^0x73756263ULL));sync_visual(a);assign_initial_faith(a,mix64(h^0x6661697468ULL));agents.push_back(a);active_ids_.push_back(i);}
    std::fill(region_residents_.begin(),region_residents_.end(),0);std::fill(region_x_sum_.begin(),region_x_sum_.end(),0);std::fill(region_y_sum_.begin(),region_y_sum_.end(),0);for(Id id:active_ids_){const auto&a=agents[id];++region_residents_[a.location];region_x_sum_[a.location]+=a.x;region_y_sum_[a.location]+=a.y;}
    capture_presence_snapshot(0);
    // Optional external corpus: missing folder is a silent no-op.
    load_patroll_directory(std::filesystem::path("data/patroll/generated"),nullptr);
}
Id World::region_at(uint16_t x,uint16_t y) const noexcept {if(x>=width||y>=height||!region_cols)return invalid_id;return Id(y/region_size)*region_cols+x/region_size;}
TerrainKind World::terrain_at(uint16_t x,uint16_t y) const noexcept {if(x>=width||y>=height||terrain.empty())return TerrainKind::Plains;return terrain[size_t(y)*width+x];}
Id World::next_region(Id from,Id target) const noexcept {
    if(from>=locations.size()||target>=locations.size()||!region_cols)return invalid_id;
    if(from==target)return from;
    const int fx=int(region_x(from)),fy=int(region_y(from)),tx=int(region_x(target)),ty=int(region_y(target));
    if(fx!=tx)return Id(int64_t(from)+(tx>fx?1:-1));
    return Id(int64_t(from)+(ty>fy?region_cols:-int(region_cols)));
}

void World::add_mod(Mod& mod) {
    mods_.push_back(&mod); mod_enabled_.push_back(1);
    try { WorldRegistrar registrar(*this,components_,actions_,action_callbacks_,action_owners_,mods_.size()-1); mod.on_register(registrar); mod.on_attach(*this,uint32_t(agents.size())); if(mod_intents_enabled_&&mod.supplies_intents())mod_supplies_intents_=true; }
    catch(const std::exception& e) { mod_enabled_.back()=0; mod_errors_.push_back(std::string(mod.name())+" initialization failed: "+e.what()); }
    catch(...) { mod_enabled_.back()=0; mod_errors_.push_back(std::string(mod.name())+" initialization failed: unknown exception"); }
}
void World::enable_mod_intents(bool on) noexcept {
    mod_intents_enabled_=on;
    mod_supplies_intents_=false;
    if(!on)return;
    for(Mod* mod:mods_)if(mod->supplies_intents()){mod_supplies_intents_=true;break;}
}
void World::fill_agent_view(Id agent,AgentView& out) const noexcept {
    out=AgentView{};
    if(agent>=agents.size()||!agents[agent].active)return;
    const Agent& a=agents[agent];
    out.id=agent;out.location=a.location;out.city=city_of_agent(agent);out.destination=a.destination;
    out.tick=tick;out.x=a.x;out.y=a.y;out.energy=a.energy;
    out.clay=a.clay;out.brick=a.brick;out.stone=a.stone;
    for(size_t k=0;k<4;++k)out.inventory[k]=a.inventory[k];
    out.faith=a.faith;out.devotion=a.faith_devotion;out.doubt=a.faith_doubt;
    out.short_goal=a.short_goal;out.tool_tier=tool_tier(agent);
}
bool World::dispatch_intent(Id agent,const ActionIntent& intent) {
    if(intent.action==UINT32_MAX||agent>=agents.size()||!agents[agent].active)return false;
    // execute_builtin_action() falls through to climb() for ids outside the
    // documented range, so an unknown high id must be rejected here instead of
    // being reinterpreted as another action.
    if(intent.action>=uint32_t(BuiltinAction::PlaceBlock)&&intent.action<=uint32_t(BuiltinAction::GatherStone))
        return execute_builtin_action(intent.action,agent,intent.target,intent.argument);
    if(intent.action>=uint32_t(BuiltinAction::PlaceBlock))return false;
    return execute_action(intent.action,agent,intent.target,intent.argument);
}
size_t World::events_since(uint64_t since_tick,Event* out,size_t capacity) const noexcept {
    if(!out||!capacity)return 0;
    const size_t first=chronicle.first_at_or_after(since_tick);
    const size_t available=chronicle.size()-first;
    const size_t count=available<capacity?available:capacity;
    for(size_t i=0;i<count;++i)out[i]=chronicle.at(first+i);
    return count;
}
uint32_t World::population_at(Id loc) const noexcept { uint32_t count=0; for(Id id:active_ids_) count+=agents[id].active&&agents[id].location==loc; return count; }
void World::record_presence(PresenceRecord record) noexcept {
    if(!presence_history)return;
    if(presence_count<presence_history_capacity){presence_history[(presence_begin+presence_count)%presence_history_capacity]=record;++presence_count;}
    else{presence_history[presence_begin]=record;presence_begin=(presence_begin+1)%presence_history_capacity;++presence_dropped;}
}
void World::capture_presence_snapshot(uint64_t at_tick) noexcept {
    record_presence({at_tick,Id(active_ids_.size()),uint32_t(active_ids_.size()),invalid_id,invalid_id,PresenceKind::SnapshotStart});
    for(Id id:active_ids_)if(id<agents.size()&&agents[id].active)record_presence({at_tick,id,agents[id].generation,invalid_id,agents[id].location,PresenceKind::SnapshotAgent});
}
bool World::query_presence(Id loc,uint64_t start_tick,uint64_t end_tick,std::ostream& out) const {
    if(loc>=locations.size()){out<<"error: unknown location id "<<loc<<" (valid ids 0-"<<(locations.size()?locations.size()-1:0)<<")\n";return false;}
    if(start_tick>end_tick){out<<"error: time range start "<<start_tick<<" is after end "<<end_tick<<"\n";return false;}
    if(end_tick>tick){
        out<<"note: requested range ends at tick "<<end_tick<<" but the simulation is at tick "<<tick<<" (year "<<(tick/360+1)<<"); clamping to the present\n";
        end_tick=tick;
    }
    if(start_tick>tick){
        out<<"note: requested start tick "<<start_tick<<" is beyond the current simulation tick "<<tick<<"; showing tick "<<tick<<"\n";
        start_tick=end_tick=tick;
    }
    auto at=[&](size_t i)->const PresenceRecord&{return presence_history[(presence_begin+i)%presence_history_capacity];};
    size_t snapshot=presence_count;uint32_t expected=0;
    for(size_t i=0;i<presence_count;++i)if(at(i).kind==PresenceKind::SnapshotStart&&at(i).tick<=start_tick){const uint32_t n=at(i).generation;if(i+size_t(n)<presence_count){bool complete=true;for(size_t k=1;k<=n;++k)if(at(i+k).kind!=PresenceKind::SnapshotAgent||at(i+k).tick!=at(i).tick){complete=false;break;}if(complete){snapshot=i;expected=n;}}}
    if(snapshot==presence_count){out<<"error: requested time is older than retained presence history (oldest tick ";if(presence_count)out<<at(0).tick;else out<<tick;out<<")\n";return false;}
    struct State{uint32_t generation{};Id location{invalid_id};};std::vector<State> state(agents.size());
    for(size_t k=1;k<=expected;++k){const auto&r=at(snapshot+k);if(r.agent<state.size())state[r.agent]={r.generation,r.to};}
    std::vector<std::pair<Id,uint32_t>> found;
    auto include=[&](Id id,uint32_t gen){if(std::find(found.begin(),found.end(),std::pair<Id,uint32_t>{id,gen})==found.end())found.emplace_back(id,gen);};
    for(Id id=0;id<state.size();++id)if(state[id].location==loc)include(id,state[id].generation);
    for(size_t i=snapshot+1+expected;i<presence_count;++i){const auto&r=at(i);if(r.tick>end_tick)break;if(r.kind!=PresenceKind::Change||r.tick<=start_tick||r.agent>=state.size())continue;State& s=state[r.agent];if(r.from==loc||r.to==loc)include(r.agent,r.generation);if(r.from==invalid_id){s={r.generation,r.to};}else if(s.generation==r.generation)s.location=r.to;}
    std::sort(found.begin(),found.end());out<<"Presence at "<<location_name(seed,loc)<<" during tick "<<start_tick;if(end_tick!=start_tick)out<<"-"<<end_tick;out<<" (year "<<(start_tick/360+1);if(end_tick/360!=start_tick/360)out<<"-"<<(end_tick/360+1);out<<"): "<<found.size()<<" agents\n";
    for(const auto&[id,gen]:found)out<<"  "<<agent_name(seed,id,gen)<<"\n";
    if(found.empty())out<<"  no recorded visitors\n";return true;
}
Relationship& World::relationship(Id id,Id peer) noexcept { return agents[id].relations[peer%relationship_capacity]; }
bool World::known_resource(Id id,Id current,Id& loc,uint8_t& confidence) {
    if(id>=agents.size()||!agents[id].active)return false;
    for(size_t i=0;i<mods_.size();++i) if(mod_enabled_[i]) try { if(mods_[i]->known_resource(id,current,loc,confidence)){confidence=uint8_t(std::min<uint32_t>(100,uint32_t(confidence)*(60U+agents[id].core.intellect/2U)/100U));return true;} }
    catch(const std::exception& e) { mod_enabled_[i]=0; mod_errors_.push_back(std::string(mods_[i]->name())+" knowledge hook failed at tick "+std::to_string(tick)+": "+e.what()); chronicle.push({tick,uint16_t(EventType::ModError),Id(i),invalid_id,0,invalid_id,0,0,0,0}); }
    catch(...) { mod_enabled_[i]=0; mod_errors_.push_back(std::string(mods_[i]->name())+" knowledge hook failed at tick "+std::to_string(tick)+": unknown exception"); chronicle.push({tick,uint16_t(EventType::ModError),Id(i),invalid_id,0,invalid_id,0,0,0,0}); }
    return false;
}
bool World::execute_action(Id action,Id actor,Id target,int32_t argument) {
    if(action>=Id(BuiltinAction::PlaceBlock)&&action<=Id(BuiltinAction::GatherStone)) return execute_builtin_action(action,actor,target,argument);
    if(action>=action_callbacks_.size()||!action_callbacks_[action]||actor>=agents.size()||!agents[actor].active)return false;
    const size_t owner=action_owners_[action]; if(owner>=mods_.size()||!mod_enabled_[owner])return false;
    try { action_callbacks_[action](*this,actor,target,argument); return true; }
    catch(const std::exception& e) { mod_enabled_[owner]=0; mod_errors_.push_back(std::string(mods_[owner]->name())+" action failed: "+e.what()); chronicle.push({tick,uint16_t(EventType::ModError),Id(owner),invalid_id,0,invalid_id,0,0,0,0}); }
    catch(...) { mod_enabled_[owner]=0; mod_errors_.push_back(std::string(mods_[owner]->name())+" action failed: unknown exception"); chronicle.push({tick,uint16_t(EventType::ModError),Id(owner),invalid_id,0,invalid_id,0,0,0,0}); }
    return false;
}
bool World::execute_builtin_action(Id action,Id actor,Id target,int32_t argument) {
    last_action_error_.clear();
    if(actor>=agents.size()||!agents[actor].active) { last_action_error_="action rejected: agent "+std::to_string(actor)+" is not active"; return false; }
    if(agents[actor].x>=width||agents[actor].y>=height) { last_action_error_="action rejected: agent "+std::to_string(actor)+" is outside the world"; return false; }
    // F4 production actions act on the agent's standing cell; target/argument
    // are unused, which keeps the existing CLI action syntax sufficient.
    if(action==Id(BuiltinAction::GatherClay)) return gather_clay(actor,&last_action_error_);
    if(action==Id(BuiltinAction::GatherStone)) return gather_stone(actor,&last_action_error_);
    if(action==Id(BuiltinAction::FireBrick)) return fire_brick(actor,&last_action_error_);
    if(action==Id(BuiltinAction::BuildBlock)) return build_block(actor,Id(target),&last_action_error_);
    uint32_t macro_index=uint32_t(target);
    if(macro_index>=uint32_t(width)*uint32_t(height)) macro_index=uint32_t(agents[actor].y)*width+agents[actor].x;
    const uint16_t macro_x=uint16_t(macro_index%width),macro_y=uint16_t(macro_index/width);
    const uint32_t packed=uint32_t(argument);
    const uint8_t micro_x=uint8_t(packed&0x0FU),micro_y=uint8_t((packed>>4)&0x0FU);
    const Id block_type=Id((packed>>8)&0xFFU);
    if(action==Id(BuiltinAction::PlaceBlock)) return place_block(actor,macro_x,macro_y,micro_x,micro_y,block_type?block_type:1,&last_action_error_);
    if(action==Id(BuiltinAction::RemoveBlock)) return remove_block(actor,macro_x,macro_y,micro_x,micro_y,&last_action_error_);
    return climb(actor,macro_x,macro_y,micro_x,micro_y,&last_action_error_);
}
bool World::place_block(Id agent,uint16_t macro_x,uint16_t macro_y,uint8_t micro_x,uint8_t micro_y,Id block_type,std::string* diagnostic) {
    auto fail=[&](const std::string& message){ last_action_error_=message; if(diagnostic)*diagnostic=message; return false; };
    if(agent>=agents.size()||!agents[agent].active) return fail("place_block rejected: agent "+std::to_string(agent)+" is not active");
    if(macro_x>=width||macro_y>=height) return fail("place_block rejected: macro cell ("+std::to_string(macro_x)+","+std::to_string(macro_y)+") is outside the "+std::to_string(width)+"x"+std::to_string(height)+" world");
    if(micro_x>=micro_per_macro_axis||micro_y>=micro_per_macro_axis) return fail("place_block rejected: micro offset ("+std::to_string(micro_x)+","+std::to_string(micro_y)+") is outside 0..9");
    if(grid.empty()) return fail("place_block rejected: world has no micro grid");
    if(block_type==0||block_type>block_types_.size()) return fail("place_block rejected: unknown block type id "+std::to_string(block_type)+" for agent "+std::to_string(agent));
    const uint32_t macro_index=uint32_t(macro_y)*width+macro_x;
    MicroCell& cell=grid.micro_at(macro_index,micro_x,micro_y);
    if(micro_stack_full(cell)) return fail("place_block rejected: block stack full at ("+std::to_string(macro_x)+","+std::to_string(macro_y)+") micro ("+std::to_string(micro_x)+","+std::to_string(micro_y)+"), capacity "+std::to_string(micro_block_capacity));
    const BlockType& type=block_types_[block_type-1];
    const uint8_t level=uint8_t(cell.base_height+cell.block_count+1);
    const uint8_t tier=tool_tier(agent);
    if(tier<type.required_tool_tier) return fail("place_block rejected: block type '"+std::string(block_type_name(block_type))+"' requires tool tier "+std::to_string(type.required_tool_tier)+"; agent "+std::to_string(agent)+" has tier "+std::to_string(tier));
    if(!agent_can_place_at(*this,agents[agent],macro_x,macro_y,micro_x,micro_y,level)) return fail("place_block rejected: target level "+std::to_string(level)+" at ("+std::to_string(macro_x)+","+std::to_string(macro_y)+") micro ("+std::to_string(micro_x)+","+std::to_string(micro_y)+") is out of reach for agent "+std::to_string(agent)+" standing at height "+std::to_string(agents[agent].position_height)+" (max "+std::to_string(int(agents[agent].position_height)+int(block_reach_levels))+"); climb adjacent first");
    const int cost=1+int(type.hardness)/2;
    if(agents[agent].energy<cost) return fail("place_block rejected: agent "+std::to_string(agent)+" has "+std::to_string(agents[agent].energy)+" energy, needs "+std::to_string(cost));
    cell.blocks[cell.block_count++]=uint8_t(block_type);
    agents[agent].energy-=cost;
    record({tick,uint16_t(EventType::BlockPlaced),agent,region_at(macro_x,macro_y),int32_t(block_type),macro_index,macro_x,macro_y,int8_t(int(micro_x)-int(agents[agent].micro_x)),int8_t(int(micro_y)-int(agents[agent].micro_y))});
    note_block_dirty(macro_index*micro_per_macro_area+uint32_t(micro_y)*micro_per_macro_axis+micro_x);
    if(block_type==kiln_block_type_)track_kiln_cell(macro_index*micro_per_macro_area+uint32_t(micro_y)*micro_per_macro_axis+micro_x,true);
    else track_kiln_cell(macro_index*micro_per_macro_area+uint32_t(micro_y)*micro_per_macro_axis+micro_x,false);
    if(diagnostic)diagnostic->clear();
    last_action_error_.clear();
    return true;
}
bool World::remove_block(Id agent,uint16_t macro_x,uint16_t macro_y,uint8_t micro_x,uint8_t micro_y,std::string* diagnostic) {
    auto fail=[&](const std::string& message){ last_action_error_=message; if(diagnostic)*diagnostic=message; return false; };
    if(agent>=agents.size()||!agents[agent].active) return fail("remove_block rejected: agent "+std::to_string(agent)+" is not active");
    if(macro_x>=width||macro_y>=height) return fail("remove_block rejected: macro cell ("+std::to_string(macro_x)+","+std::to_string(macro_y)+") is outside the world");
    if(micro_x>=micro_per_macro_axis||micro_y>=micro_per_macro_axis) return fail("remove_block rejected: micro offset ("+std::to_string(micro_x)+","+std::to_string(micro_y)+") is outside 0..9");
    if(grid.empty()) return fail("remove_block rejected: world has no micro grid");
    const uint32_t macro_index=uint32_t(macro_y)*width+macro_x;
    MicroCell& cell=grid.micro_at(macro_index,micro_x,micro_y);
    if(cell.block_count==0) return fail("remove_block rejected: no block stack at ("+std::to_string(macro_x)+","+std::to_string(macro_y)+") micro ("+std::to_string(micro_x)+","+std::to_string(micro_y)+")");
    const uint8_t top=micro_top_block(cell);
    if(top==0||top>block_types_.size()) return fail("remove_block rejected: corrupt block stack at ("+std::to_string(macro_x)+","+std::to_string(macro_y)+") micro ("+std::to_string(micro_x)+","+std::to_string(micro_y)+")");
    const BlockType& type=block_types_[top-1];
    const uint8_t tier=tool_tier(agent);
    if(tier<type.required_tool_tier) return fail("remove_block rejected: block type '"+std::string(block_type_name(top))+"' requires tool tier "+std::to_string(type.required_tool_tier)+"; agent "+std::to_string(agent)+" has tier "+std::to_string(tier));
    const uint8_t level=micro_surface_height(cell);
    if(!agent_can_place_at(*this,agents[agent],macro_x,macro_y,micro_x,micro_y,level)) return fail("remove_block rejected: top block at level "+std::to_string(level)+" is out of reach for agent "+std::to_string(agent)+" standing at height "+std::to_string(agents[agent].position_height)+"; climb first");
    if(agents[agent].energy<1) return fail("remove_block rejected: agent "+std::to_string(agent)+" has no energy");
    --cell.block_count; cell.blocks[cell.block_count]=0;
    --agents[agent].energy;
    record({tick,uint16_t(EventType::BlockRemoved),agent,region_at(macro_x,macro_y),int32_t(top),macro_index,macro_x,macro_y,int8_t(int(micro_x)-int(agents[agent].micro_x)),int8_t(int(micro_y)-int(agents[agent].micro_y))});
    note_block_dirty(macro_index*micro_per_macro_area+uint32_t(micro_y)*micro_per_macro_axis+micro_x);
    track_kiln_cell(macro_index*micro_per_macro_area+uint32_t(micro_y)*micro_per_macro_axis+micro_x,
                    micro_top_block(cell)==kiln_block_type_);
    if(diagnostic)diagnostic->clear();
    last_action_error_.clear();
    return true;
}
bool World::climb(Id agent,uint16_t macro_x,uint16_t macro_y,uint8_t micro_x,uint8_t micro_y,std::string* diagnostic) {
    auto fail=[&](const std::string& message){ last_action_error_=message; if(diagnostic)*diagnostic=message; return false; };
    if(agent>=agents.size()||!agents[agent].active) return fail("climb rejected: agent "+std::to_string(agent)+" is not active");
    if(grid.empty()) return fail("climb rejected: world has no micro grid");
    if(macro_x!=agents[agent].x||macro_y!=agents[agent].y) return fail("climb rejected: target macro cell ("+std::to_string(macro_x)+","+std::to_string(macro_y)+") is not the agent's cell ("+std::to_string(agents[agent].x)+","+std::to_string(agents[agent].y)+")");
    if(micro_x>=micro_per_macro_axis||micro_y>=micro_per_macro_axis) return fail("climb rejected: micro offset ("+std::to_string(micro_x)+","+std::to_string(micro_y)+") is outside 0..9");
    int dx=int(micro_x)-int(agents[agent].micro_x);if(dx<0)dx=-dx;
    int dy=int(micro_y)-int(agents[agent].micro_y);if(dy<0)dy=-dy;
    if(dx==0&&dy==0) return fail("climb rejected: agent "+std::to_string(agent)+" already stands at that cell");
    if(dx>block_horizontal_reach||dy>block_horizontal_reach) return fail("climb rejected: target is not adjacent to agent "+std::to_string(agent));
    const uint32_t macro_index=uint32_t(macro_y)*width+macro_x;
    const MicroCell& cell=grid.micro_at(macro_index,micro_x,micro_y);
    const uint8_t surface=micro_surface_height(cell);
    const int delta=int(surface)-int(agents[agent].position_height);
    if(delta==0) return fail("climb rejected: agent "+std::to_string(agent)+" is already at height "+std::to_string(surface));
    const int distance=delta<0?-delta:delta;
    if(distance>int(climb_vertical_reach)) return fail("climb rejected: height change of "+std::to_string(distance)+" exceeds reach "+std::to_string(climb_vertical_reach)+" for agent "+std::to_string(agent));
    if(agents[agent].energy<1) return fail("climb rejected: agent "+std::to_string(agent)+" has no energy");
    agents[agent].position_height=surface;
    agents[agent].micro_x=micro_x; agents[agent].micro_y=micro_y;
    begin_visual_leg(agents[agent]);
    --agents[agent].energy;
    record({tick,uint16_t(EventType::Climbed),agent,region_at(macro_x,macro_y),int32_t(surface),macro_index,macro_x,macro_y,int8_t(dx),int8_t(dy)});
    if(diagnostic)diagnostic->clear();
    last_action_error_.clear();
    return true;
}
Id World::spawn_agent(const Agent& template_agent,Id parent_a,Id parent_b) {
    if(active_ids_.size()>=max_agent_slots_)return invalid_id;
    Id id; uint32_t generation=1;
    if(!free_slots_.empty()) { id=free_slots_.back(); free_slots_.pop_back(); generation=agents[id].generation+1; }
    else { if(agents.size()>=max_agent_slots_)return invalid_id; id=Id(agents.size()); }
    Agent child=template_agent; child.active=true; child.generation=generation; child.destination=child.travel_origin=invalid_id;
    child.travel_left=0; child.move_dx=child.move_dy=0; child.zero_energy_ticks=0; child.hunger_phase=0;
    child.rng=mix64(seed^(uint64_t(id)<<32)^(uint64_t(generation)<<8)^tick);
    anchor_agent_micro(grid,child,mix64(seed^(uint64_t(id)<<32)^(uint64_t(generation)<<8)^tick^0x73706177ULL));
    sync_visual(child);
    if(parent_a<agents.size()&&parent_b<agents.size())
        inherit_faith(child,agents[parent_a],agents[parent_b],mix64(child.rng^0x6661697468ULL));
    else assign_initial_faith(child,mix64(child.rng^0x6661697468ULL));
    for(auto& relation:child.relations)relation.peer=invalid_id;
    if(id==agents.size())agents.push_back(child);else agents[id]=child;
    active_ids_.push_back(id);
    for(size_t m=0;m<mods_.size();++m)if(mod_enabled_[m])try{mods_[m]->on_birth(*this,id,parent_a,parent_b);}
    catch(const std::exception& e){mod_enabled_[m]=0;mod_errors_.push_back(std::string(mods_[m]->name())+" birth hook failed: "+e.what());chronicle.push({tick,uint16_t(EventType::ModError),Id(m)});}
    catch(...){mod_enabled_[m]=0;mod_errors_.push_back(std::string(mods_[m]->name())+" birth hook failed: unknown exception");chronicle.push({tick,uint16_t(EventType::ModError),Id(m)});}
    if(child.faction<factions.size()&&factions[child.faction].active)++factions[child.faction].member_count;
    record_presence({tick+1,id,agents[id].generation,invalid_id,agents[id].location,PresenceKind::Change});
    record({tick,uint16_t(EventType::Birth),parent_a,id,int32_t(parent_b),child.location,child.x,child.y,0,0});
    add_relation(agents[parent_a],id,5,0,5); add_relation(agents[parent_b],id,5,0,5);
    add_relation(agents[id],parent_a,4,0,5); add_relation(agents[id],parent_b,4,0,5);
    return id;
}
void World::kill_agent(Id id,EventType cause,Id killer) {
    if(id>=agents.size()||!agents[id].active)return;
    Agent& victim=agents[id]; const Id faction=victim.faction; const Id place=victim.location;record_presence({tick+1,id,victim.generation,place,invalid_id,PresenceKind::Change});
    if(killer<agents.size()&&killer!=id)record({tick,uint16_t(EventType::Kill),killer,id,relation_value(agents[killer],id,&Relationship::grudge),place,victim.x,victim.y,0,0});
    record({tick,uint16_t(EventType::Death),id,killer,int32_t(cause),place,victim.x,victim.y,0,0});
    for(size_t m=0;m<mods_.size();++m)if(mod_enabled_[m])try{mods_[m]->on_death(*this,id);}
    catch(const std::exception& e){mod_enabled_[m]=0;mod_errors_.push_back(std::string(mods_[m]->name())+" death hook failed: "+e.what()); chronicle.push({tick,uint16_t(EventType::ModError),Id(m)});}
    catch(...){mod_enabled_[m]=0;mod_errors_.push_back(std::string(mods_[m]->name())+" death hook failed: unknown exception"); chronicle.push({tick,uint16_t(EventType::ModError),Id(m)});}
    if(faction<factions.size()&&factions[faction].active) {
        Faction& f=factions[faction]; if(f.member_count)--f.member_count;
        if(f.leader==id) {
            const Id fallen=id; f.leader=invalid_id;
            for(Id other:active_ids_)if(other!=id&&agents[other].active&&agents[other].faction==faction){f.leader=other;break;}
            if(f.leader!=invalid_id)record({tick,uint16_t(EventType::LeaderChanged),f.leader,faction,int32_t(fallen),agents[f.leader].location,agents[f.leader].x,agents[f.leader].y,0,0});
        }
        if(f.member_count==0) { f.active=false; std::fill(f.territory.begin(),f.territory.end(),0); for(auto& loc:locations)if(loc.faction_owner==faction)loc.faction_owner=invalid_id; record({tick,uint16_t(EventType::FactionDestroyed),id,faction,0,place,victim.x,victim.y,0,0}); }
    }
    for(Id other:active_ids_)if(other!=id&&agents[other].active)for(auto& relation:agents[other].relations)if(relation.peer==id)relation={invalid_id,0,0,0};
    for(City& city:cities)if(city.mayor==id)city.mayor=invalid_id;
    victim.active=false; victim.faction=invalid_id; newly_dead_.push_back(id);
}
void World::compact_population() {
    size_t write=0;
    for(Id id:active_ids_)if(agents[id].active)active_ids_[write++]=id;
    active_ids_.resize(write);
    for(Id id:newly_dead_)free_slots_.push_back(id);
    newly_dead_.clear();
}
bool World::try_birth(Id parent_a,Id parent_b,uint64_t social_roll) {
    Agent& a=agents[parent_a]; Agent& b=agents[parent_b];
    if(!a.active||!b.active||a.location!=b.location||a.birth_cooldown||b.birth_cooldown||a.age<18||b.age<18||a.age>55||b.age>55||a.energy<58||b.energy<58)return false;
    if(a.location>=locations.size()||locations[a.location].resources[size_t(ResourceKind::Food)]<25)return false;
    int affinity_a=0,affinity_b=0; for(const auto&r:a.relations)if(r.peer==parent_b)affinity_a=r.affinity; for(const auto&r:b.relations)if(r.peer==parent_a)affinity_b=r.affinity;
    const bool natalist=a.faction==b.faction&&a.faction<factions.size()&&factions[a.faction].active&&factions[a.faction].decree==1&&a.decree_belief==1&&b.decree_belief==1;
    if(affinity_a<5||affinity_b<5||social_roll%(natalist?60U:100U)!=0)return false;
    const uint32_t local_capacity=std::max<uint32_t>(24,locations[a.location].resources[size_t(ResourceKind::Food)]/50);
    if(a.location<region_residents_.size()&&region_residents_[a.location]>local_capacity)return false;
    Agent child{}; child.location=a.location; const int x0=int(region_x(a.location))*region_size,y0=int(region_y(a.location))*region_size;
    child.x=uint16_t(std::clamp((int(a.x)+int(b.x))/2,x0,std::min<int>(width,x0+region_size)-1));
    child.y=uint16_t(std::clamp((int(a.y)+int(b.y))/2,y0,std::min<int>(height,y0+region_size)-1));
    child.age=0; child.energy=80; child.birth_cooldown=400;
    if(a.decree_belief==b.decree_belief){child.decree_belief=a.decree_belief;child.decree_trust=uint8_t(std::min(100U,(unsigned(a.decree_trust)+unsigned(b.decree_trust))/2));}
    uint64_t mix=mix64(social_roll^seed^tick^(uint64_t(parent_a)<<32)^parent_b);
    auto blend=[&](uint8_t lhs,uint8_t rhs){int noise=int((mix>>8)%11)-5; mix=mix64(mix); return uint8_t(std::clamp((int(lhs)+int(rhs))/2+noise,0,100));};
    child.core={blend(a.core.endurance,b.core.endurance),blend(a.core.intellect,b.core.intellect),blend(a.core.strength,b.core.strength),blend(a.core.agility,b.core.agility),blend(a.core.perception,b.core.perception)};
    child.traits={blend(a.traits.greed,b.traits.greed),blend(a.traits.loyalty,b.traits.loyalty),blend(a.traits.cruelty,b.traits.cruelty),blend(a.traits.curiosity,b.traits.curiosity),blend(a.traits.trust,b.traits.trust)};
    if(a.faction==b.faction)child.faction=a.faction; else if(a.traits.loyalty>b.traits.loyalty)child.faction=a.faction; else child.faction=b.faction;
    if(locations[a.location].resources[size_t(ResourceKind::Food)]>=20)locations[a.location].resources[size_t(ResourceKind::Food)]-=20;
    a.energy-=5; b.energy-=5; a.birth_cooldown=b.birth_cooldown=400;
    return spawn_agent(child,parent_a,parent_b)!=invalid_id;
}
std::vector<std::string> World::mod_state(Id id) const {
    std::vector<std::string> result; std::ostringstream out;
    for(const Mod* mod:mods_) { out.str({}); out.clear(); try { mod->inspect_agent(*this,id,out); } catch(...) { out<<"inspection hook failed"; } const std::string state=out.str(); if(!state.empty())result.push_back(std::string(mod->name())+": "+state); }
    return result;
}

// ---------------------------------------------------------------------------
// F4 city detection / suburbs / mayor
// ---------------------------------------------------------------------------
void World::note_block_dirty(uint32_t micro_index) noexcept {
    if(grid.empty()||micro_index>=grid.micro_count())return;
    if(city_rescan_pending_)return;
    if(bit_test(dirty_bits_,micro_index))return;
    if(dirty_cells_.size()>=city_dirty_capacity){city_rescan_pending_=true;return;}
    bit_set(dirty_bits_,micro_index);
    dirty_cells_.push_back(micro_index);
}
bool World::city_owns_micro(uint32_t micro_index) const noexcept {
    for(const City& city:cities)
        if(city.active&&std::binary_search(city.cells.begin(),city.cells.end(),micro_index))return true;
    return false;
}
bool World::city_territory_has(const City& city,uint16_t macro_x,uint16_t macro_y) const noexcept {
    const size_t bit=size_t(macro_y)*size_t(width)+size_t(macro_x);
    const size_t word=bit>>6;
    return word<city.territory.size()&&((city.territory[word]>>(bit&63))&1ULL)!=0;
}
void World::assign_mayor(City& city,bool force_elect,bool emit_event) {
    auto resident=[&](Id id) {
        if(id>=agents.size()||!agents[id].active)return false;
        const Agent& agent=agents[id];
        return agent.x<width&&agent.y<height&&city_territory_has(city,agent.x,agent.y);
    };
    Id best=invalid_id;
    int best_score=std::numeric_limits<int>::min();
    uint32_t people=0;
    for(Id id:active_ids_) {
        if(!resident(id))continue;
        const Agent& agent=agents[id];
        ++people;
        const int score=int(agent.core.intellect)+int(agent.core.perception)+int(agent.traits.loyalty)+
                        int(agent.traits.trust)+int(std::max(0,agent.energy))/4;
        if(score>best_score||(score==best_score&&(best==invalid_id||id<best))){best_score=score;best=id;}
    }
    city.population=people;
    if(!force_elect&&resident(city.mayor))return;
    Id chosen=best;
    for(const PolicyEntry& entry:policies_) {
        if(entry.name!="mayor_selection")continue;
        if(entry.owner!=size_t(-1)&&(entry.owner>=mod_enabled_.size()||!mod_enabled_[entry.owner]))continue;
        uint32_t choice=best==invalid_id?uint32_t(invalid_id):uint32_t(best);
        bool accepted=false;
        try { accepted=entry.callback(*this,entry.name,uint32_t(city.id),choice); }
        catch(const std::exception& e) {
            if(entry.owner<mod_enabled_.size())mod_enabled_[entry.owner]=0;
            const std::string who=entry.owner<mods_.size()?std::string(mods_[entry.owner]->name()):std::string("engine.policy");
            mod_errors_.push_back(who+" mayor_selection hook failed: "+e.what());
            chronicle.push({tick,uint16_t(EventType::ModError),Id(entry.owner),invalid_id});
            accepted=false;
        }
        catch(...) {
            if(entry.owner<mod_enabled_.size())mod_enabled_[entry.owner]=0;
            const std::string who=entry.owner<mods_.size()?std::string(mods_[entry.owner]->name()):std::string("engine.policy");
            mod_errors_.push_back(who+" mayor_selection hook failed: unknown exception");
            chronicle.push({tick,uint16_t(EventType::ModError),Id(entry.owner),invalid_id});
            accepted=false;
        }
        if(!accepted)continue;
        if(choice==uint32_t(invalid_id)){chosen=invalid_id;break;}
        if(resident(Id(choice))){chosen=Id(choice);break;}
        const std::string who=entry.owner<mods_.size()?std::string(mods_[entry.owner]->name()):std::string("engine.policy");
        mod_errors_.push_back(who+" mayor_selection returned non-resident agent "+std::to_string(choice)+
                              " for city "+std::to_string(city.id)+"; built-in mayor kept");
    }
    if(chosen==city.mayor)return;
    const Id previous=city.mayor;
    city.mayor=chosen;
    if(emit_event)record({tick,uint16_t(EventType::MayorChanged),chosen,city.id,int32_t(previous),invalid_id,
                          city.center_macro_x,city.center_macro_y,0,0});
}
void World::form_city(const std::vector<uint32_t>& cells,const std::vector<uint32_t>& interior,bool emit_events) {
    if(cities.size()>=city_max_cities)return;
    std::vector<uint32_t> merged;
    merged.reserve(cells.size()+interior.size());
    merged.insert(merged.end(),cells.begin(),cells.end());
    merged.insert(merged.end(),interior.begin(),interior.end());
    std::sort(merged.begin(),merged.end());
    merged.erase(std::unique(merged.begin(),merged.end()),merged.end());
    if(merged.empty())return;
    int min_x=INT_MAX,max_x=INT_MIN,min_y=INT_MAX,max_y=INT_MIN;
    for(uint32_t index:merged) {
        const int gx=global_micro_x(grid,index),gy=global_micro_y(grid,index);
        min_x=std::min(min_x,gx);max_x=std::max(max_x,gx);
        min_y=std::min(min_y,gy);max_y=std::max(max_y,gy);
    }
    City city;
    city.id=CityId(cities.size());
    city.center_macro_x=uint16_t(((min_x+max_x)/2)/global_micro_axis());
    city.center_macro_y=uint16_t(((min_y+max_y)/2)/global_micro_axis());
    city.cells=std::move(merged);
    city.territory.assign((size_t(width)*size_t(height)+63)/64,0);
    for(uint32_t index:city.cells) {
        const uint32_t macro=index/micro_per_macro_area;
        city.territory[macro>>6]|=uint64_t(1)<<(macro&63);
    }
    city.formed_tick=tick;
    // Abandonment probe: a cell that actually carries a block at formation (an
    // interior cell is free and would look "missing" immediately).
    city.probe=city.cells.empty()?0:city.cells.front();
    for(uint32_t index:city.cells)if(micro_occupied(grid,index)){city.probe=index;break;}
    cities.push_back(std::move(city));
    City& formed=cities.back();
    assign_mayor(formed,true,false);
    if(emit_events) {
        const uint32_t centre=uint32_t(formed.center_macro_y)*width+formed.center_macro_x;
        record({tick,uint16_t(EventType::CityFormed),formed.mayor,formed.id,int32_t(formed.population),centre,
                formed.center_macro_x,formed.center_macro_y,0,0});
        if(formed.mayor!=invalid_id)
            record({tick,uint16_t(EventType::MayorChanged),formed.mayor,formed.id,int32_t(invalid_id),invalid_id,
                    formed.center_macro_x,formed.center_macro_y,0,0});
    }
}
void World::candidate_for_component(const std::vector<uint32_t>& component) {
    if(component.empty()||component.size()<suburb_min_blocks)return;
    if(city_candidates_.size()>=city_max_candidates)return;
    const uint32_t probe=component.front();
    for(const CityCandidate& candidate:city_candidates_)
        if(std::binary_search(component.begin(),component.end(),candidate.probe))return;
    for(const Suburb& suburb:suburbs)
        if(suburb.active&&std::binary_search(component.begin(),component.end(),suburb.probe))return;
    city_candidates_.push_back({probe,tick});
}
void World::process_dirty_blocks() {
    if(grid.empty()){dirty_cells_.clear();return;}
    if(city_rescan_pending_) {
        city_rescan_pending_=false;
        dirty_cells_.clear();
        std::fill(dirty_bits_.begin(),dirty_bits_.end(),0);
        rebuild_city_state_from_blocks(true,false);
        return;
    }
    if(dirty_cells_.empty())return;
    const size_t count=dirty_cells_.size();
    for(size_t i=0;i<count;++i) {
        const uint32_t index=dirty_cells_[i];
        bit_clear(dirty_bits_,index);
        if(!micro_occupied(grid,index)||city_owns_micro(index))continue;
        ComponentScan scan;
        if(!scan_block_component(grid,index,city_scan_queue_,city_component_,city_interior_,city_flood_queue_,
                                 city_scan_bits_,city_flood_marks_,scan))continue;
        if(scan.has_interior) {
            if(cities.size()<city_max_cities)form_city(city_component_,city_interior_,true);
            continue;
        }
        if(city_component_.size()<suburb_min_blocks)continue;
        bool inside=false;
        for(uint32_t member:city_component_) {
            const uint32_t macro=member/micro_per_macro_area;
            const uint16_t mx=uint16_t(macro%width),my=uint16_t(macro/width);
            for(const City& city:cities)if(city.active&&city_territory_has(city,mx,my)){inside=true;break;}
            if(inside)break;
        }
        if(!inside)candidate_for_component(city_component_);
    }
    if(dirty_cells_.size()==count)dirty_cells_.clear();
    else dirty_cells_.erase(dirty_cells_.begin(),dirty_cells_.begin()+std::ptrdiff_t(count));
}
void World::rebuild_city_state_from_blocks(bool emit_events,bool clear_existing) {
    if(clear_existing){cities.clear();suburbs.clear();city_candidates_.clear();}
    if(grid.empty())return;
    // dirty_bits_ doubles as the "already scanned" marker during a full rebuild;
    // the dirty queue is empty on both callers (overflow rescan / migration).
    std::fill(dirty_bits_.begin(),dirty_bits_.end(),0);
    for(size_t macro=0;macro<grid.macro_count();++macro) {
        const MacroCell& cell=grid.macro_at(uint32_t(macro));
        for(size_t offset=0;offset<micro_per_macro_area;++offset) {
            if(cell.micros[offset].block_count==0)continue;
            const uint32_t index=uint32_t(macro*micro_per_macro_area+offset);
            if(bit_test(dirty_bits_,index)||city_owns_micro(index))continue;
            ComponentScan scan;
            if(!scan_block_component(grid,index,city_scan_queue_,city_component_,city_interior_,city_flood_queue_,
                                     city_scan_bits_,city_flood_marks_,scan))continue;
            for(uint32_t member:city_component_)bit_set(dirty_bits_,member);
            if(scan.has_interior) {
                if(cities.size()<city_max_cities)form_city(city_component_,city_interior_,emit_events);
                continue;
            }
            if(city_component_.size()<suburb_min_blocks)continue;
            bool inside=false;
            for(uint32_t member:city_component_) {
                const uint32_t member_macro=member/micro_per_macro_area;
                const uint16_t mx=uint16_t(member_macro%width),my=uint16_t(member_macro/width);
                for(const City& city:cities)if(city.active&&city_territory_has(city,mx,my)){inside=true;break;}
                if(inside)break;
            }
            if(!inside)candidate_for_component(city_component_);
        }
    }
    std::fill(dirty_bits_.begin(),dirty_bits_.end(),0);
}
void World::maintain_city_state() {
    // Mayor replacement runs every frame: kill_agent() clears the mayor slot, so
    // the replacement is prompt instead of waiting for the 8-tick sweep.
    for(City& city:cities) {
        if(!city.active)continue;
        const bool missing=city.mayor==invalid_id||city.mayor>=agents.size()||!agents[city.mayor].active||
                           agents[city.mayor].x>=width||agents[city.mayor].y>=height||
                           !city_territory_has(city,agents[city.mayor].x,agents[city.mayor].y);
        // With no known residents the 8-tick sweep is enough; this keeps the
        // per-tick path cheap for empty or abandoned cities.
        if(missing&&city.population>0)assign_mayor(city,true,true);
    }
    if(tick%city_maintenance_interval!=0)return;
    for(City& city:cities) {
        if(!city.active)continue;
        assign_mayor(city,false,true); // refresh population; emit if the sweep elects
        const uint32_t probe=city.probe;
        if(probe<grid.micro_count()&&micro_occupied(grid,probe)){city.missing_since_tick=0;continue;}
        if(!city.missing_since_tick)city.missing_since_tick=tick?tick:1;
        if(tick>=city.missing_since_tick&&tick-city.missing_since_tick>=city_abandon_ticks) {
            city.active=false;
            city.mayor=invalid_id;
            city.population=0;
            record({tick,uint16_t(EventType::CityAbandoned),invalid_id,city.id,0,invalid_id,
                    city.center_macro_x,city.center_macro_y,0,0});
        }
    }
    for(Suburb& suburb:suburbs) {
        if(!suburb.active)continue;
        if(micro_occupied(grid,suburb.probe)){suburb.absent_since_tick=0;continue;}
        if(!suburb.absent_since_tick)suburb.absent_since_tick=tick?tick:1;
        if(tick>=suburb.absent_since_tick&&tick-suburb.absent_since_tick>=suburb_abandon_ticks) {
            suburb.active=false;
            record({tick,uint16_t(EventType::SuburbAbandoned),invalid_id,suburb.id,0,suburb.city,0,0,0,0});
        }
    }
    for(size_t i=0;i<city_candidates_.size();) {
        const CityCandidate candidate=city_candidates_[i];
        if(!micro_occupied(grid,candidate.probe)){city_candidates_.erase(city_candidates_.begin()+std::ptrdiff_t(i));continue;}
        if(tick<candidate.first_tick+suburb_persist_ticks){++i;continue;}
        ComponentScan scan;
        if(!scan_block_component(grid,candidate.probe,city_scan_queue_,city_component_,city_interior_,city_flood_queue_,
                                 city_scan_bits_,city_flood_marks_,scan)||scan.has_interior||
           city_component_.size()<suburb_min_blocks) {
            city_candidates_.erase(city_candidates_.begin()+std::ptrdiff_t(i));
            continue;
        }
        bool inside=false;
        for(uint32_t member:city_component_) {
            const uint32_t macro=member/micro_per_macro_area;
            const uint16_t mx=uint16_t(macro%width),my=uint16_t(macro/width);
            for(const City& city:cities)if(city.active&&city_territory_has(city,mx,my)){inside=true;break;}
            if(inside)break;
        }
        if(inside){city_candidates_.erase(city_candidates_.begin()+std::ptrdiff_t(i));continue;}
        CityId nearest=invalid_city;
        uint64_t best_distance=UINT64_MAX;
        const int gx=global_micro_x(grid,city_component_.front()),gy=global_micro_y(grid,city_component_.front());
        for(const City& city:cities) {
            if(!city.active)continue;
            const int64_t dx=int64_t(gx)-(int64_t(city.center_macro_x)*global_micro_axis()+global_micro_axis()/2);
            const int64_t dy=int64_t(gy)-(int64_t(city.center_macro_y)*global_micro_axis()+global_micro_axis()/2);
            const uint64_t distance=uint64_t(dx*dx+dy*dy);
            if(distance<best_distance||(distance==best_distance&&city.id<nearest)){best_distance=distance;nearest=city.id;}
        }
        if(nearest==invalid_city){++i;continue;}
        if(suburbs.size()<city_max_suburbs) {
            Suburb suburb;
            suburb.id=uint32_t(suburbs.size());
            suburb.city=nearest;
            suburb.cells=city_component_;
            suburb.formed_tick=tick;
            suburb.probe=suburb.cells.front();
            const uint32_t macro=suburb.probe/micro_per_macro_area;
            const uint16_t mx=uint16_t(macro%width),my=uint16_t(macro/width);
            suburbs.push_back(std::move(suburb));
            const City& owner=cities[nearest];
            record({tick,uint16_t(EventType::SuburbFormed),owner.mayor,Id(suburbs.back().id),
                    int32_t(suburbs.back().cells.size()),Id(nearest),mx,my,0,0});
        }
        city_candidates_.erase(city_candidates_.begin()+std::ptrdiff_t(i));
    }
}
void World::update_city_state() {
    process_dirty_blocks();
    maintain_city_state();
}

void World::step(uint32_t count) {
    for(uint32_t frame=0;frame<count;++frame) {
        // F4 city sub-step: dirty-block ring detection, then mayors/probes. This
        // is deliberately inside the existing world-update phase (the tick phase
        // order and every RNG stream stay untouched).
        update_city_state();
        const size_t population_at_start=active_ids_.size();
        for(auto& faction:factions)if(faction.raid_cooldown)--faction.raid_cooldown;
        // Stock regeneration, spoilage, and cooldowns advance in eight-tick batches.
        // This keeps large maps linear in their tile regions without touching every stock
        // on every simulation tick; average resource flow remains the same.
        if(tick%8==0)for(auto& location:locations)for(size_t k=0;k<resource_kind_count;++k){
            uint32_t regen=uint32_t(location.regen[k])*8U;if(k==size_t(ResourceKind::Food)&&tick%160<24)regen=std::max(4U,regen/2);
            const uint32_t cap=k==size_t(ResourceKind::Food)?6000U:120000U;
            location.resources[k]=std::min<uint32_t>(cap,location.resources[k]+regen);
            if(k==size_t(ResourceKind::Food)&&location.resources[k]>40)--location.resources[k];
            location.shortage_cooldown[k]=uint16_t(location.shortage_cooldown[k]>8?location.shortage_cooldown[k]-8:0);
        }
        for(size_t p=0;p<population_at_start;++p) {
            const Id i=active_ids_[p]; Agent& a=agents[i]; if(!a.active)continue;
            if(a.birth_cooldown)--a.birth_cooldown;
            if(a.dialogue_cooldown)--a.dialogue_cooldown;
            if(tick>0&&tick%160==0&&a.inventory[size_t(ResourceKind::Food)]>24)a.inventory[size_t(ResourceKind::Food)]-=uint16_t(std::max(1,a.inventory[size_t(ResourceKind::Food)]/16));
            if(a.wounds&&tick%48==0) { if(a.items[size_t(ItemKind::Medicine)]){--a.items[size_t(ItemKind::Medicine)];a.wounds=uint16_t(a.wounds>12?a.wounds-12:0);}else --a.wounds; }
            if(a.wounds>=10&&tick%10==0&&a.energy>0&&a.core.endurance<45)--a.energy;
            if(a.energy<56&&a.location<locations.size()&&locations[a.location].resources[size_t(ResourceKind::Food)]){--locations[a.location].resources[size_t(ResourceKind::Food)];a.energy=std::min(80+int(a.core.endurance)/2,a.energy+14);}
            if(a.energy<62&&a.items[size_t(ItemKind::Ration)]) { --a.items[size_t(ItemKind::Ration)];a.energy=std::min(80+int(a.core.endurance)/2,a.energy+18); }
            if(a.energy<68&&a.inventory[size_t(ResourceKind::Food)]) { --a.inventory[size_t(ResourceKind::Food)]; a.energy=std::min(80+int(a.core.endurance)/2,a.energy+9); }
            if(a.energy<42&&a.inventory[size_t(ResourceKind::Herbs)]) { --a.inventory[size_t(ResourceKind::Herbs)]; a.energy=std::min(80+int(a.core.endurance)/2,a.energy+14); }
            a.rng=mix64(a.rng); const uint32_t roll=uint32_t(a.rng>>32);
            wander_agent_micro(a,roll);
            // F6 religion: periodic vision, gated on city life so worlds with no
            // settlements (and the frozen ASCII goldens) never enter this path.
            if(!cities.empty()&&faiths_.size()&&a.faith_devotion>=vision_min_devotion&&agent_in_city(i)&&
               mix64(seed^(uint64_t(i)<<32)^tick^0x766973696f6eULL)%vision_period==0) {
                const uint64_t vh=mix64(seed^(uint64_t(i)<<32)^tick^0x766973696f6eULL^0x9e3779b97f4a7c15ULL);
                FaithId source=(a.faith!=255&&size_t(a.faith)<faiths_.size()&&(vh&3))?FaithId(a.faith)
                                                                                 :faiths_[size_t((vh>>2)%faiths_.size())].id;
                receive_vision(i,source,nullptr);
            }
            // F8 mod intent channel. One false branch when no intent mod is
            // attached/enabled: no RNG draws, no allocation, no state change.
            bool mod_acted=false;
            if(mod_supplies_intents_) {
                AgentView view;
                fill_agent_view(i,view);
                for(size_t m=0;m<mods_.size();++m) {
                    if(!mod_enabled_[m])continue;
                    ActionIntent intent;
                    bool supplied=false;
                    try { supplied=mods_[m]->supplies_intents()&&mods_[m]->on_agent_tick(*this,i,view,intent); }
                    catch(const std::exception& e) { mod_enabled_[m]=0; mod_errors_.push_back(std::string(mods_[m]->name())+" intent hook failed at tick "+std::to_string(tick)+": "+e.what()); record({tick,uint16_t(EventType::ModError),Id(m)}); }
                    catch(...) { mod_enabled_[m]=0; mod_errors_.push_back(std::string(mods_[m]->name())+" intent hook failed at tick "+std::to_string(tick)+": unknown exception"); record({tick,uint16_t(EventType::ModError),Id(m)}); }
                    if(supplied&&dispatch_intent(i,intent)){mod_acted=true;break;}
                }
            }
            // F5 construction: one utility gate before the gather/travel choice.
            // It only fires for an idle agent with spare energy and bricks, and a
            // failed attempt falls straight through to normal survival behaviour.
            bool construction_acted=false;
            bool f6_acted=false;
            if(!mod_acted&&a.destination==invalid_id&&a.energy>=construction_min_energy) {
                if(a.brick>0) {
                    Id construction_site=invalid_id;
                    if(choose_construction_site(i,construction_site,nullptr))
                        construction_acted=build_block(i,construction_site,nullptr);
                }
                // F6 economy: worlds with a kiln take the clay->brick loop. F7
                // widens the gate to city worlds so agents can bootstrap the first
                // kiln from stone; golden runs have no city and no kiln, so they
                // never enter either branch.
                if(!construction_acted&&(has_kiln_||!cities.empty())&&a.fire_timer==0)
                    f6_acted=economy_step(i,nullptr);
                if(!construction_acted&&!f6_acted&&!dialogue_fragments_.empty()&&a.dialogue_cooldown==0) {
                    if(a.short_goal==uint8_t(ShortGoal::Preach)&&agent_in_city(i))
                        f6_acted=run_dialogue(i,nullptr);
                    else if(agent_in_city(i)&&
                            mix64(seed^(uint64_t(i)<<32)^tick^0x6469616cULL)%dialogue_period==0)
                        f6_acted=run_dialogue(i,nullptr);
                }
            }
            // While a brick is firing, hold the economy agent's attention so the
            // normal survival/travel decision cannot hijack the job mid-cycle.
            if(a.destination==invalid_id&&a.fire_timer>0&&has_kiln_)f6_acted=true;
            if(a.destination!=invalid_id) move_one_tile(a,tick,i,*this);
            else if(!construction_acted&&!f6_acted&&!mod_acted) {
                Id remembered=invalid_id; uint8_t confidence=0;
                const bool knows=known_resource(i,a.location,remembered,confidence);
                const bool low_energy=a.energy<66;
                size_t desired_index=0; int best_desire=-1;
                for(size_t k=0;k<resource_kind_count;++k) {
                    const int stock=int(locations[a.location].resources[k]);
                    const int value=resource_need(a,k)+(k==locations[a.location].specialty?18:0)+std::min(45,stock/3)-(stock<4?18:0);
                    if(value>best_desire){best_desire=value;desired_index=k;}
                }
                const ResourceKind desired=ResourceKind(desired_index);
                const bool local_scarce=locations[a.location].resources[desired_index]<10;
                const bool emergency_food=a.energy<42&&locations[a.location].resources[size_t(ResourceKind::Food)]>0;
                if(emergency_food)desired_index=size_t(ResourceKind::Food);
                const int gather_bias=emergency_food?100:std::clamp((local_scarce?22:78)+(int(a.traits.curiosity)-50)/2-(int(a.traits.greed)-50)/4+(int(a.core.perception)-50)/5,12,94);
                const bool travel_to_memory=knows&&confidence>=35&&remembered<locations.size()&&remembered!=a.location&&low_energy&&local_scarce&&(roll%100U)<80U;
                const bool gather=emergency_food||(!travel_to_memory&&(roll%100U)<uint32_t(gather_bias));
                if(gather) {
                    Location& place=locations[a.location];
                    ResourceKind kind=desired;
                    const size_t k=size_t(kind); const TerrainKind tile=terrain_at(a.x,a.y);const uint32_t yield=1U+a.core.strength/35U+std::min<uint16_t>(2,a.items[size_t(ItemKind::Tool)])+(place.biome==TerrainKind::Forest&&kind==ResourceKind::Timber)+(tile==TerrainKind::OreVein&&kind==ResourceKind::Ore)+(tile==TerrainKind::HerbGrove&&kind==ResourceKind::Herbs)+(place.river_nearby&&kind==ResourceKind::Herbs); const uint32_t take=std::min<uint32_t>(place.resources[k],yield);
                    const int min_x=int(region_x(a.location))*region_size,min_y=int(region_y(a.location))*region_size;
                    const uint16_t oldx=a.x,oldy=a.y;const uint16_t nx=uint16_t(std::clamp(int(a.x)+int((roll>>8)%3)-1,min_x,std::min<int>(width,min_x+region_size)-1));const uint16_t ny=uint16_t(std::clamp(int(a.y)+int((roll>>11)%3)-1,min_y,std::min<int>(height,min_y+region_size)-1));if(terrain_at(nx,ny)!=TerrainKind::River){a.x=nx;a.y=ny;anchor_agent_micro(grid,a,mix64(seed^(uint64_t(i)<<32)^tick^uint64_t(roll)^0x67617468ULL));begin_visual_leg(a);}else{a.x=oldx;a.y=oldy;}
                    if(take) {
                        place.resources[k]-=take; a.inventory[k]=uint16_t(std::min<uint32_t>(999,a.inventory[k]+take));
                        if(kind==ResourceKind::Food)a.energy=std::min(80+int(a.core.endurance)/2,a.energy+int32_t(take*4));
                        if(a.faction<factions.size()&&factions[a.faction].active&&a.inventory[k]>4&&(roll%2==0)){--a.inventory[k];++factions[a.faction].pooled[k];}
                        record({tick,uint16_t(EventType::Gather),i,a.location,int32_t(take),Id(k),a.x,a.y,0,0});
                        if(a.items[size_t(ItemKind::Tool)]&&roll%40==0)--a.items[size_t(ItemKind::Tool)];
                        if(kind==ResourceKind::Ore&&a.energy>0)--a.energy;
                        if(kind==ResourceKind::Ore||kind==ResourceKind::Timber) a.core.strength=uint8_t(std::min(100,int(a.core.strength)+(roll%32==0)));
                        if(kind==ResourceKind::Herbs) a.core.perception=uint8_t(std::min(100,int(a.core.perception)+(roll%64==0)));
                        if(kind==ResourceKind::Food&&a.core.endurance<100&&roll%80==0)++a.core.endurance;
                        if(place.resources[k]<8&&place.shortage_cooldown[k]==0){place.shortage_cooldown[k]=96;record({tick,uint16_t(EventType::Shortage),i,a.location,int32_t(k),a.location,a.x,a.y,0,0});}
                    }
                } else {
                    Id target=a.location;
                    if(travel_to_memory)target=remembered;
                    else if(a.energy<45&&knows&&confidence>=35&&remembered!=a.location)target=remembered;
                    else if(local_scarce||a.energy>=45) {
                        int best_score=std::numeric_limits<int>::min();
                        for(size_t ei=edge_offsets_[a.location];ei<edge_offsets_[size_t(a.location)+1];++ei){const auto& edge=edges[ei];
                            const Location& neighbor=locations[edge.to]; int score=std::numeric_limits<int>::min();
                            for(size_t k=0;k<resource_kind_count;++k) {
                                const int need=resource_need(a,k); const int available=int(std::min<uint32_t>(neighbor.resources[k],180));
                                const int candidate=need+available/3+(k==neighbor.specialty?16:0)+(neighbor.river_nearby&&k==size_t(ResourceKind::Herbs)?10:0)-int(edge.cost)-int(edge.hazard)/4;
                                if(candidate>score)score=candidate;
                            }
                            score+=int(a.traits.curiosity)/20;
                            if(score>best_score){best_score=score;target=edge.to;}
                        }
                    }
                    // Sparse regions pull toward nearby inhabited places, forming settlements and family networks.
                    if(tick%100==99&&a.location<region_residents_.size()&&region_residents_[a.location]<=1){uint32_t best_population=region_residents_[a.location];Id migration_target=target;for(size_t ei=edge_offsets_[a.location];ei<edge_offsets_[size_t(a.location)+1];++ei){const Id candidate=edges[ei].to;const uint32_t crowd=region_residents_[candidate];const uint32_t value=crowd*100U+uint32_t(locations[candidate].settlement_level)*80U+std::min<uint32_t>(60,locations[candidate].resources[size_t(ResourceKind::Food)]/100);const uint32_t current=best_population*100U+uint32_t(locations[a.location].settlement_level)*80U+std::min<uint32_t>(60,locations[a.location].resources[size_t(ResourceKind::Food)]/100);if(value>current&&crowd>best_population){best_population=crowd;migration_target=candidate;}}if(migration_target!=target){target=migration_target;a.migrating=true;}}
                    if(target!=a.location) {
                        const Id next=next_region(a.location,target); const Edge* chosen=nullptr;
                        for(size_t ei=edge_offsets_[a.location];ei<edge_offsets_[size_t(a.location)+1];++ei)if(edges[ei].to==next){chosen=&edges[ei];break;}
                        if(chosen&&a.energy>int(chosen->cost+chosen->hazard))begin_travel(a,*chosen,*this);
                    }
                    if(a.destination!=invalid_id)move_one_tile(a,tick,i,*this);
                }
            }
            // F7: advance the visual interpolation trail. Rendering-only work in
            // the existing per-agent block: no RNG draws, no logical position or
            // timing change, no allocation.
            advance_visual(a);
            craft_agent(*this,i,roll);
            if(a.fire_timer) {
                --a.fire_timer;
                if(!a.fire_timer) {
                    if(a.brick<UINT16_MAX)++a.brick;
                    record({tick,uint16_t(EventType::BrickFired),i,invalid_id,int32_t(a.brick),invalid_id,a.x,a.y,0,0});
                }
            }
            if(++a.hunger_phase>=8) { a.hunger_phase=0; if(a.energy>0)--a.energy; }
            if(a.energy<=0) { if(a.zero_energy_ticks<UINT16_MAX)++a.zero_energy_ticks; if(a.zero_energy_ticks==1)record({tick,uint16_t(EventType::Starvation),i,a.location,0,a.location,a.x,a.y,0,0}); }
            else a.zero_energy_ticks=0;
            if(a.zero_energy_ticks>=160+uint16_t(a.core.endurance))kill_agent(i,EventType::Starvation);
            if(tick>0&&tick%360==0&&a.age<UINT16_MAX) { ++a.age; if(a.age>=90)kill_agent(i,EventType::Death); }
            if(!a.active)continue;
        }
        // Build a deterministic, contiguous per-region contact index. This replaces
        // the old nearby-ID scan, which missed encounters when IDs were spatially dispersed.
        std::fill(contact_counts_.begin(),contact_counts_.end(),0);
        for(Id id:active_ids_)if(agents[id].active&&agents[id].location<locations.size())++contact_counts_[agents[id].location];
        contact_offsets_[0]=0;
        for(size_t r=0;r<locations.size();++r){contact_offsets_[r+1]=contact_offsets_[r]+contact_counts_[r];contact_cursor_[r]=contact_offsets_[r];}
        for(Id id:active_ids_)if(agents[id].active&&agents[id].location<locations.size()){const uint32_t r=agents[id].location;contact_local_[id]=contact_cursor_[r]-contact_offsets_[r];contact_ids_[contact_cursor_[r]++]=id;}
        // Pair encounters update directed relationships and may form families, factions, raids, or births.
        if(population_at_start>1) for(size_t p=0;p<population_at_start;++p) {
            const Id i=active_ids_[p]; if(!agents[i].active)continue;
            const uint64_t social=mix64(seed^(tick*0x9e3779b97f4a7c15ULL)^(uint64_t(i)*0xd1b54a32d192ed03ULL));
            Id peer=invalid_id;const Id region=agents[i].location;
            if(region>=locations.size()||contact_counts_[region]<2)continue;
            const uint32_t local=contact_local_[i],count=contact_counts_[region];
            uint32_t pick=uint32_t(social%uint64_t(count-1));if(pick>=local)++pick;
            peer=contact_ids_[contact_offsets_[region]+pick];
            Agent& a=agents[i]; Agent& b=agents[peer];
            if(a.faction==b.faction&&a.faction<factions.size()&&factions[a.faction].active&&factions[a.faction].decree&&social%7==0){const uint8_t decree=factions[a.faction].decree;Agent* sender=nullptr;Agent* receiver=nullptr;Id sender_id=invalid_id,receiver_id=invalid_id;if(a.decree_belief==decree&&b.decree_belief!=decree&&a.traits.trust>20){sender=&a;receiver=&b;sender_id=i;receiver_id=peer;}else if(b.decree_belief==decree&&a.decree_belief!=decree&&b.traits.trust>20){sender=&b;receiver=&a;sender_id=peer;receiver_id=i;}if(sender&&receiver){receiver->decree_belief=decree;receiver->decree_trust=uint8_t(std::min(100U,unsigned(sender->decree_trust)*3/4+20U));add_relation(*sender,receiver_id,2,0,1);record({tick,uint16_t(EventType::Propaganda),sender_id,receiver_id,int32_t(decree),a.faction,receiver->x,receiver->y,0,0});}}
            const int warmth=(int(a.traits.trust)+int(b.traits.trust)+int(a.traits.loyalty)+int(b.traits.loyalty))/4;
            add_relation(a,peer,warmth>55?1:0,0,1); add_relation(b,i,warmth>55?1:0,0,1);
            const int mutual_grudge=relation_value(a,peer,&Relationship::grudge)+relation_value(b,i,&Relationship::grudge);
            const int mutual_trust=relation_value(a,peer,&Relationship::trust)+relation_value(b,i,&Relationship::trust);
            const int mutual_affinity=relation_value(a,peer,&Relationship::affinity)+relation_value(b,i,&Relationship::affinity);
            const bool local_shortage=locations[a.location].resources[size_t(ResourceKind::Food)]<18||locations[a.location].resources[locations[a.location].specialty]<12;
            const bool contested=a.location<locations.size()&&locations[a.location].faction_owner!=invalid_id&&a.faction!=locations[a.location].faction_owner;
            const int rally_pressure=(a.decree_belief==2&&a.faction!=b.faction)?20:0;
            const int aggression=std::clamp(int(a.traits.cruelty)+int(a.traits.greed)/2+mutual_grudge*2+int(local_shortage)*24+int(contested)*18+rally_pressure-mutual_trust-mutual_affinity/2,0,220);
            const uint32_t conflict_gate=uint32_t(std::max(900,12000-aggression*40));
            // Barter only happens when both sides have a surplus the other currently values.
            if(social%17==0) {
                size_t offer_a=resource_kind_count,offer_b=resource_kind_count;
                for(size_t ka=0;ka<resource_kind_count&&offer_a==resource_kind_count;++ka)if(a.inventory[ka]>=5&&resource_need(a,ka)<34&&resource_need(b,ka)>24)
                    for(size_t kb=0;kb<resource_kind_count;++kb)if(kb!=ka&&b.inventory[kb]>=4&&resource_need(b,kb)<38&&resource_need(a,kb)>24){offer_a=ka;offer_b=kb;break;}
                if(offer_a<resource_kind_count&&offer_b<resource_kind_count&&!(a.traits.greed>90&&social%3!=0)&&!(b.traits.greed>90&&social%3==0)) {
                    --a.inventory[offer_a]; --b.inventory[offer_b]; ++b.inventory[offer_a]; ++a.inventory[offer_b];
                    add_relation(a,peer,1,0,2);add_relation(b,i,1,0,2);
                    record({tick,uint16_t(EventType::Trade),i,peer,int32_t(offer_a),Id(offer_b),a.x,a.y,0,0});
                }
            }
            if(a.faction==invalid_id&&b.faction==invalid_id&&factions.size()<32&&social%5000==0) {
                const Id leader=a.traits.loyalty>=b.traits.loyalty?i:peer; const Id faction=Id(factions.size());
                Faction f{}; f.id=faction;f.leader=leader;f.member_count=2;f.specialty=uint8_t(a.location%resource_kind_count);f.territory.assign((locations.size()+63)/64,0);f.territory[a.location/64]|=uint64_t(1)<<(a.location%64);factions.push_back(std::move(f));
                a.faction=b.faction=faction;record({tick,uint16_t(EventType::FactionFormed),leader,faction,int32_t(leader==i?peer:i),a.location,a.x,a.y,0,0});
            } else if(a.faction<factions.size()&&factions[a.faction].active&&b.faction==invalid_id&&warmth>42&&social%19==0) {
                b.faction=a.faction;++factions[a.faction].member_count;record({tick,uint16_t(EventType::FactionJoined),peer,a.faction,0,a.location,b.x,b.y,0,0});
            }
            if(a.faction<factions.size()&&b.faction<factions.size()&&a.faction!=b.faction&&factions[a.faction].active&&factions[b.faction].active&&factions[a.faction].raid_cooldown==0&&factions[b.faction].raid_cooldown==0&&social%conflict_gate==0) {
                const Id faction_a=a.faction,faction_b=b.faction;
                factions[faction_a].raid_cooldown=96;factions[faction_b].raid_cooldown=64; const size_t kind=size_t(factions[faction_b].specialty)%resource_kind_count;
                uint32_t stolen=0;if(factions[faction_b].pooled[kind]){--factions[faction_b].pooled[kind];++factions[faction_a].pooled[kind];stolen=1;}
                record({tick,uint16_t(EventType::FactionAttack),i,faction_b,int32_t(peer),a.location,a.x,a.y,0,0});
                add_relation(a,peer,0,4,-3);add_relation(b,i,0,5,-4);
                const int weapon=int(a.items[size_t(ItemKind::Weapon)]>0)*(2+int(a.item_quality[size_t(ItemKind::Weapon)]/50));
                const int armor=std::min<int>(2,b.items[size_t(ItemKind::Armor)])+int(b.item_quality[size_t(ItemKind::Armor)]/60);
                const int raw_injury=1+int(a.traits.cruelty>55)+int(stolen!=0)+(aggression>140)+weapon+int(a.core.strength>75);
                const int injury=std::max(1,raw_injury-armor-int(b.core.agility/45)); b.energy=std::max(0,b.energy-injury);b.wounds=uint16_t(std::min<int>(100,int(b.wounds)+std::max(1,raw_injury*2-armor*3)));
                if(armor&&social%4==0)--b.items[size_t(ItemKind::Armor)];
                if(weapon&&social%6==0)--a.items[size_t(ItemKind::Weapon)];
                record({tick,uint16_t(EventType::Conflict),i,peer,injury,a.location,a.x,a.y,0,0});
                if((b.energy<=injury&&(a.traits.cruelty>42||weapon>0))||(b.wounds>=10&&(mutual_grudge>=1||local_shortage||contested||a.traits.cruelty>58)&&social%2==0))kill_agent(peer,EventType::FactionAttack,i);
            } else if(aggression>88&&social%conflict_gate==0) {
                size_t stolen_kind=resource_kind_count;
                for(size_t k=0;k<resource_kind_count;++k)if(b.inventory[k]>0&&resource_need(a,k)>30){stolen_kind=k;break;}
                if(stolen_kind<resource_kind_count&&a.traits.greed>48) {
                    --b.inventory[stolen_kind];++a.inventory[stolen_kind];add_relation(a,peer,0,3,-2);add_relation(b,i,0,7,-4);b.wounds=uint16_t(std::min<int>(100,int(b.wounds)+1));
                    record({tick,uint16_t(EventType::Theft),i,peer,int32_t(stolen_kind),a.location,a.x,a.y,0,0});
                } else {
                    const int weapon=int(a.items[size_t(ItemKind::Weapon)]>0)*(2+int(a.item_quality[size_t(ItemKind::Weapon)]/50));const int armor=std::min<int>(2,b.items[size_t(ItemKind::Armor)])+int(b.item_quality[size_t(ItemKind::Armor)]/60);
                    const int raw_injury=1+int(a.traits.cruelty>72)+weapon+int(a.core.strength>75);const int injury=std::max(1,raw_injury-armor-int(b.core.agility/45));b.energy=std::max(0,b.energy-injury);b.wounds=uint16_t(std::min<int>(100,int(b.wounds)+std::max(1,raw_injury*2-armor*3)));
                    if(armor&&social%4==0)--b.items[size_t(ItemKind::Armor)];if(weapon&&social%6==0)--a.items[size_t(ItemKind::Weapon)];
                    add_relation(a,peer,0,2,-1);add_relation(b,i,0,5,-3);
                    record({tick,uint16_t(EventType::Conflict),i,peer,injury,a.location,a.x,a.y,0,0});
                    if((b.energy<=injury&&(a.traits.cruelty>52||(weapon>0&&aggression>115)))||(b.wounds>=10&&a.traits.cruelty>48&&(mutual_grudge>=1||local_shortage||contested||aggression>145)&&social%2==0))kill_agent(peer,EventType::Conflict,i);
                }
            } else if(a.faction<factions.size()&&a.faction==b.faction&&factions[a.faction].active&&social%35==0) {
                size_t kind=resource_kind_count;for(size_t k=0;k<resource_kind_count;++k)if(a.inventory[k]){kind=k;break;}
                if(kind<resource_kind_count&&b.inventory[kind]<a.inventory[kind]){--a.inventory[kind];++b.inventory[kind];add_relation(a,peer,2,0,2);add_relation(b,i,3,0,2);record({tick,uint16_t(EventType::Share),i,peer,1,Id(kind),a.x,a.y,0,0});}
                else if(a.energy>90&&b.energy<40){a.energy-=2;b.energy+=2;add_relation(a,peer,2,0,2);add_relation(b,i,3,0,2);record({tick,uint16_t(EventType::Share),i,peer,2,invalid_id,a.x,a.y,0,0});}
            }
            if(agents[i].active&&agents[peer].active)try_birth(i,peer,social);
        }
        if(tick%100==99) {
            for(auto& faction:factions)if(faction.active) {
                if(faction.crisis_cooldown)faction.crisis_cooldown=uint16_t(faction.crisis_cooldown>100?faction.crisis_cooldown-100:0);
                if(faction.decree_cooldown)faction.decree_cooldown=uint16_t(faction.decree_cooldown>100?faction.decree_cooldown-100:0);
                uint64_t energy_sum=0;uint32_t members=0;
                for(Id id:active_ids_)if(agents[id].active&&agents[id].faction==faction.id){energy_sum+=uint32_t(std::max(0,agents[id].energy));++members;}
                faction.member_count=members;
                if(!members){faction.active=false;std::fill(faction.territory.begin(),faction.territory.end(),0);for(auto& loc:locations)if(loc.faction_owner==faction.id)loc.faction_owner=invalid_id;record({tick,uint16_t(EventType::FactionDestroyed),faction.leader,faction.id,0});continue;}
                // The pool supports members who are low on energy before upkeep is charged.
                for(Id id:active_ids_)if(faction.pooled[size_t(ResourceKind::Food)]&&agents[id].active&&agents[id].faction==faction.id&&agents[id].energy<(agents[id].decree_belief==1?62:(agents[id].decree_belief==3?36:48))) {
                    --faction.pooled[size_t(ResourceKind::Food)];agents[id].energy=std::min(80+int(agents[id].core.endurance)/2,agents[id].energy+10);energy_sum+=10;
                    record({tick,uint16_t(EventType::Share),faction.leader,id,2,invalid_id,agents[id].x,agents[id].y,0,0});
                }
                const uint32_t upkeep=std::max(1U,members/32);
                auto& food=faction.pooled[size_t(ResourceKind::Food)];food=food>upkeep?food-upkeep:0;
                if(tick%500==99)for(size_t k=1;k<resource_kind_count;++k){const uint32_t cost=std::max(1U,upkeep/3);faction.pooled[k]=faction.pooled[k]>cost?faction.pooled[k]-cost:0;}
                const uint32_t avg_energy=uint32_t(energy_sum/members);
                const uint32_t food_support=std::min<uint32_t>(180,food*10/members);
                const uint32_t material_support=std::min<uint32_t>(70,(faction.pooled[1]+faction.pooled[2]+faction.pooled[3])*2/members);
                uint32_t span=0;for(uint64_t word:faction.territory)span+=std::popcount(word);
                const int overreach=std::max(0,int(members)-int(span)*45)/3;
                const uint32_t score=uint32_t(std::clamp(int(avg_energy*4+food_support+material_support)-overreach,0,1000));
                faction.stability=uint16_t((uint32_t(faction.stability)*2+score)/3);
                if(faction.stability<600&&faction.decree_cooldown==0){const uint8_t decree=(food<uint32_t(members*2)||avg_energy<42)?3:(faction.stability<410?2:1);faction.decree=decree;faction.decree_cooldown=800;if(faction.leader<agents.size()&&agents[faction.leader].active){agents[faction.leader].decree_belief=decree;agents[faction.leader].decree_trust=100;}Id center=faction.leader<agents.size()?agents[faction.leader].location:invalid_id;record({tick,uint16_t(EventType::FactionDecree),faction.leader,faction.id,decree,center,0,0,0,0});}
                if(faction.stability==0) {
                    const Id former_leader=faction.leader;for(Id id:active_ids_)if(agents[id].active&&agents[id].faction==faction.id){agents[id].faction=invalid_id;add_relation(agents[id],former_leader,0,5,-4);}
                    faction.active=false;faction.member_count=0;std::fill(faction.territory.begin(),faction.territory.end(),0);for(auto& loc:locations)if(loc.faction_owner==faction.id)loc.faction_owner=invalid_id;
                    record({tick,uint16_t(EventType::FactionDestroyed),former_leader,faction.id,1});continue;
                }
                if(faction.stability<520&&faction.crisis_cooldown==0) {
                    faction.crisis_cooldown=500;
                    Id crisis_place=invalid_id;for(Id loc=0;loc<locations.size();++loc)if(faction.territory[loc/64]&(uint64_t(1)<<(loc%64))){crisis_place=loc;break;}
                    record({tick,uint16_t(EventType::FactionCrisis),faction.leader,faction.id,int32_t(faction.stability),crisis_place});
                }
                if(faction.stability<400) {
                    Id defector=invalid_id;int weakest=INT_MAX;
                    for(Id id:active_ids_)if(agents[id].active&&agents[id].faction==faction.id) {
                        const int score=int(agents[id].traits.loyalty)+int(agents[id].traits.trust)+agents[id].energy/4-relation_value(agents[id],faction.leader,&Relationship::grudge)*2;
                        if(score<weakest){weakest=score;defector=id;}
                    }
                    const uint64_t choice=mix64(seed^tick^(uint64_t(faction.id)<<32)^uint64_t(defector));
                    if(defector!=invalid_id&&choice%1000<uint64_t(std::min<int>(700,(400-faction.stability)*3))) {
                        Agent& rebel=agents[defector];const Id old_leader=faction.leader;rebel.faction=invalid_id;if(faction.member_count)--faction.member_count;
                        add_relation(rebel,old_leader,0,8,-5);if(old_leader<agents.size()&&agents[old_leader].active)add_relation(agents[old_leader],defector,0,5,-3);
                        record({tick,uint16_t(EventType::Defection),defector,faction.id,int32_t(old_leader),rebel.location,rebel.x,rebel.y,0,0});
                        if(faction.member_count==0){faction.active=false;std::fill(faction.territory.begin(),faction.territory.end(),0);for(auto& loc:locations)if(loc.faction_owner==faction.id)loc.faction_owner=invalid_id;record({tick,uint16_t(EventType::FactionDestroyed),defector,faction.id,0,rebel.location,rebel.x,rebel.y,0,0});}
                    }
                }
            }
            std::fill(territory_presence_.begin(),territory_presence_.end(),0);
            for(Id id:active_ids_)if(agents[id].active&&agents[id].faction<factions.size()&&factions[agents[id].faction].active&&agents[id].location<locations.size())++territory_presence_[size_t(agents[id].faction)*locations.size()+agents[id].location];
            for(Id loc=0;loc<locations.size();++loc){const Id previous=locations[loc].faction_owner;uint32_t highest=0;Id owner=invalid_id;for(Id f=0;f<factions.size();++f)if(factions[f].active){const uint32_t score=uint32_t(territory_presence_[size_t(f)*locations.size()+loc])*factions[f].stability/700;if(score>highest){highest=score;owner=f;}}owner=highest?owner:invalid_id;locations[loc].faction_owner=owner;if(owner!=previous){const Id actor=owner<factions.size()?factions[owner].leader:(previous<factions.size()?factions[previous].leader:invalid_id);record({tick,uint16_t(EventType::TerritoryChanged),actor,owner,int32_t(previous),loc,0,0,0,0});}}
            for(auto& f:factions)std::fill(f.territory.begin(),f.territory.end(),0);
            for(Id loc=0;loc<locations.size();++loc)if(locations[loc].faction_owner<factions.size()&&factions[locations[loc].faction_owner].active)factions[locations[loc].faction_owner].territory[loc/64]|=uint64_t(1)<<(loc%64);
            std::fill(region_residents_.begin(),region_residents_.end(),0);std::fill(region_x_sum_.begin(),region_x_sum_.end(),0);std::fill(region_y_sum_.begin(),region_y_sum_.end(),0);for(Id id:active_ids_)if(agents[id].active&&agents[id].location<locations.size()){const Id r=agents[id].location;++region_residents_[r];region_x_sum_[r]+=agents[id].x;region_y_sum_[r]+=agents[id].y;}
            const uint32_t founding_threshold=uint32_t(std::clamp<size_t>(18+active_ids_.size()/std::max<size_t>(1,locations.size()),18,80));
            for(Id loc=0;loc<locations.size();++loc){Location& place=locations[loc];const uint32_t people=region_residents_[loc];const uint8_t old=place.settlement_level;const bool supported=place.resources[size_t(ResourceKind::Food)]>250||place.faction_owner!=invalid_id;
                if(place.settlement_level==0){if(people>=founding_threshold&&supported){if(place.settlement_progress<3)++place.settlement_progress;}else if(place.settlement_progress)--place.settlement_progress;
                    bool separated=true;const int candidate_x=int(region_x_sum_[loc]/std::max(1U,people)),candidate_y=int(region_y_sum_[loc]/std::max(1U,people));const int rx=int(region_x(loc)),ry=int(region_y(loc));
                    for(int oy=std::max(0,ry-5);oy<=std::min<int>(region_rows-1,ry+5)&&separated;++oy)for(int ox=std::max(0,rx-5);ox<=std::min<int>(region_cols-1,rx+5);++ox){const Location& other=locations[size_t(oy)*region_cols+size_t(ox)];if(!other.settlement_level)continue;const int dx=int(other.settlement_x)-candidate_x,dy=int(other.settlement_y)-candidate_y;if(dx*dx+dy*dy<64*64){separated=false;break;}}
                    if(place.settlement_progress>=3&&separated){place.settlement_level=1;place.settlement_progress=0;place.settlement_x=uint16_t(region_x_sum_[loc]/std::max(1U,people));place.settlement_y=uint16_t(region_y_sum_[loc]/std::max(1U,people));
                        // A hearth needs dry, buildable ground: rivers, fords, and mountains are rejected.
                        auto habitable=[this](uint16_t x,uint16_t y){const TerrainKind kind=terrain_at(x,y);return kind!=TerrainKind::River&&kind!=TerrainKind::Ford&&kind!=TerrainKind::Mountain;};
                        bool safe=habitable(place.settlement_x,place.settlement_y);
                        if(!safe){for(int radius=1;radius<=12&&!safe;++radius)for(int dy=-radius;dy<=radius&&!safe;++dy)for(int dx=-radius;dx<=radius&&!safe;++dx){const int xx=int(place.settlement_x)+dx,yy=int(place.settlement_y)+dy;if(xx>=0&&yy>=0&&xx<width&&yy<height&&habitable(uint16_t(xx),uint16_t(yy))){place.settlement_x=uint16_t(xx);place.settlement_y=uint16_t(yy);safe=true;}}}
                        if(safe)record({tick,uint16_t(EventType::SettlementFounded),place.faction_owner<factions.size()?factions[place.faction_owner].leader:invalid_id,loc,int32_t(people),loc,place.settlement_x,place.settlement_y,0,0});
                        else { place.settlement_level=0; place.settlement_progress=0; }} }
                else if(place.settlement_level==1&&people>=80&&supported){place.settlement_level=2;record({tick,uint16_t(EventType::SettlementGrew),place.faction_owner<factions.size()?factions[place.faction_owner].leader:invalid_id,loc,int32_t(place.settlement_level),loc,place.settlement_x,place.settlement_y,0,0});}
                else if(place.settlement_level==2&&people>=180&&supported&&place.faction_owner!=invalid_id){place.settlement_level=3;record({tick,uint16_t(EventType::SettlementGrew),place.faction_owner<factions.size()?factions[place.faction_owner].leader:invalid_id,loc,int32_t(place.settlement_level),loc,place.settlement_x,place.settlement_y,0,0});}
                else if(place.settlement_level>0&&people<uint32_t(place.settlement_level*4)&&!supported){--place.settlement_level;if(!place.settlement_level)record({tick,uint16_t(EventType::SettlementAbandoned),invalid_id,loc,int32_t(old),loc,place.settlement_x,place.settlement_y,0,0});}
            }
            for(auto& f:factions)if(f.active){
                Id elected=invalid_id;int best=INT_MIN,current=INT_MIN;
                for(Id id:active_ids_)if(agents[id].active&&agents[id].faction==f.id){const int score=agents[id].traits.loyalty+agents[id].traits.trust+agents[id].energy/2-relation_value(agents[id],f.leader,&Relationship::grudge);if(id==f.leader)current=score;if(score>best){best=score;elected=id;}}
                if(elected!=invalid_id&&elected!=f.leader&&(current==INT_MIN||best>current+32)){const Id old=f.leader;f.leader=elected;record({tick,uint16_t(EventType::LeaderChanged),elected,f.id,int32_t(old),agents[elected].location,agents[elected].x,agents[elected].y,0,0});}
            }
        }
        for(size_t m=0;m<mods_.size();++m)if(mod_enabled_[m])try{mods_[m]->on_tick(*this,tick);}catch(const std::exception&e){mod_enabled_[m]=0;mod_errors_.push_back(std::string(mods_[m]->name())+" failed at tick "+std::to_string(tick)+": "+e.what());record({tick,uint16_t(EventType::ModError),Id(m)});}catch(...){mod_enabled_[m]=0;mod_errors_.push_back(std::string(mods_[m]->name())+" failed at tick "+std::to_string(tick)+": unknown exception");record({tick,uint16_t(EventType::ModError),Id(m)});}
        for(size_t e=chronicle.size();e>0;--e){const Event& ev=chronicle.at(e-1);if(ev.tick!=tick)break;if(ev.type==uint16_t(EventType::MemoryTransfer)&&ev.actor<agents.size()&&agents[ev.actor].active&&ev.value>=0&&size_t(ev.value)<agents.size()&&agents[size_t(ev.value)].active)add_relation(agents[ev.actor],Id(ev.value),2,0,1);}
        compact_population(); ++tick;if(tick%360==0)capture_presence_snapshot(tick);
    }
}

uint64_t World::state_hash() const noexcept {
    uint64_t h=mix64(seed^tick^(uint64_t(width)<<32)^(uint64_t(height)<<16));
    for(auto t:terrain)h=mix64(h^uint8_t(t));
    for(const auto& l:locations) { h=mix64(h^l.specialty^l.faction_owner^uint8_t(l.biome)^uint64_t(l.river_nearby)^(uint64_t(l.settlement_level)<<8)^(uint64_t(l.settlement_progress)<<16)^(uint64_t(l.settlement_x)<<24)^(uint64_t(l.settlement_y)<<40)); for(auto v:l.resources)h=mix64(h^v); for(auto v:l.regen)h=mix64(h^v);for(auto v:l.shortage_cooldown)h=mix64(h^v); }
    for(size_t i=0;i<region_residents_.size();++i)h=mix64(h^region_residents_[i]^mix64(region_x_sum_[i])^mix64(region_y_sum_[i]));
    for(const auto& e:edges)h=mix64(h^(uint64_t(e.from)<<32)^e.to^(uint64_t(e.cost)<<16)^(uint64_t(e.capacity)<<8)^e.hazard^(uint64_t(e.crossing)<<40));
    for(const auto& a:agents) {
        h=mix64(h^uint64_t(a.active)^(uint64_t(a.migrating)<<1)^(uint64_t(a.decree_belief)<<4)^(uint64_t(a.decree_trust)<<12)^(uint64_t(a.generation)<<16)^(uint64_t(a.zero_energy_ticks)<<32)^(uint64_t(a.birth_cooldown)<<48)^uint64_t(a.wounds));
        h=mix64(h^(uint64_t(a.location)<<48)^(uint64_t(a.destination)<<16)^(uint64_t(a.x)<<32)^(uint64_t(a.y)<<8)^uint32_t(a.energy)^a.rng);
        h=mix64(h^(uint64_t(a.age)<<32)^(uint64_t(a.core.endurance)<<24)^(uint64_t(a.core.intellect)<<16)^(uint64_t(a.core.strength)<<8)^(uint64_t(a.core.agility)<<4)^(uint64_t(a.core.perception)<<2)^(uint64_t(a.faction)<<4)^a.travel_left^(uint64_t(a.hunger_phase)<<56)^(uint64_t(a.travel_origin)<<8)^(uint8_t(a.move_dx)<<16)^(uint8_t(a.move_dy)<<20)^(uint64_t(a.travel_waypoint)<<36)^(uint64_t(a.travel_axis)<<60));
        h=mix64(h^(uint64_t(a.traits.greed)<<40)^(uint64_t(a.traits.loyalty)<<32)^(uint64_t(a.traits.cruelty)<<24)^(uint64_t(a.traits.curiosity)<<16)^(uint64_t(a.traits.trust)<<8));
        for(auto v:a.inventory)h=mix64(h^v);for(auto v:a.items)h=mix64(h^v);for(auto v:a.item_quality)h=mix64(h^v);
        for(const auto& r:a.relations)h=mix64(h^(uint64_t(r.peer)<<32)^(uint16_t(r.trust)<<16)^(uint16_t(r.grudge)<<8)^uint16_t(r.affinity));
        // F4 materials: folded only when non-zero so untouched F3-era runs keep
        // their exact state_hash (render_status prints it; grid_test pins it).
        if(a.clay||a.brick||a.fire_timer)h=mix64(h^uint64_t(a.clay)^(uint64_t(a.brick)<<16)^(uint64_t(a.fire_timer)<<32));
        // F7 stone: same non-zero-only rule. The visual interpolation fields are
        // rendering-only and stay out of the hash (like micro_fx/micro_fy).
        if(a.stone)h=mix64(h^uint64_t(a.stone)^0x73746f6e65ULL);
    }
    for(const auto& f:factions) { h=mix64(h^(uint64_t(f.id)<<32)^f.leader^f.member_count^f.specialty^uint64_t(f.active)^(uint64_t(f.decree)<<4)^(uint64_t(f.stability)<<8)^(uint64_t(f.crisis_cooldown)<<24)^(uint64_t(f.raid_cooldown)<<40)^(uint64_t(f.decree_cooldown)<<48)); for(auto v:f.pooled)h=mix64(h^v);for(auto v:f.territory)h=mix64(h^v); }
    // F4 city state. These vectors are empty for untouched runs, so the loops
    // are no-ops there; clay_nodes are intentionally not folded in (see STATE).
    for(const City& city:cities) {
        h=mix64(h^uint64_t(city.id)^(uint64_t(city.center_macro_x)<<8)^(uint64_t(city.center_macro_y)<<24)^
                uint64_t(city.mayor)^(uint64_t(city.population)<<16)^(uint64_t(city.formed_tick)<<32)^
                (uint64_t(city.active)<<4)^(uint64_t(city.missing_since_tick)<<40)^(uint64_t(city.probe)<<8));
        for(uint32_t cell:city.cells)h=mix64(h^cell^0x63697479ULL);
        for(uint64_t word:city.territory)h=mix64(h^word^0x74657272ULL);
    }
    for(const Suburb& suburb:suburbs) {
        h=mix64(h^uint64_t(suburb.id)^(uint64_t(suburb.city)<<8)^(uint64_t(suburb.formed_tick)<<16)^
                (uint64_t(suburb.probe)<<32)^(uint64_t(suburb.active)<<4)^(uint64_t(suburb.absent_since_tick)<<40));
        for(uint32_t cell:suburb.cells)h=mix64(h^cell^0x73756275ULL);
    }
    for(const CityCandidate& candidate:city_candidates_)h=mix64(h^candidate.probe^(candidate.first_tick<<32));
    for(const ConstructionSite& site:construction_sites) {
        h=mix64(h^uint64_t(site.id)^(uint64_t(site.blueprint)<<8)^(uint64_t(site.origin_cell)<<24)^
                uint64_t(site.city)^(uint64_t(site.started_tick)<<32)^(uint64_t(site.complete)<<4)^
                (uint64_t(site.built_count)<<16));
        for(uint8_t flag:site.built)h=mix64(h^uint64_t(flag)^0x6275696cULL);
    }
    for(uint32_t cell:dirty_cells_)h=mix64(h^cell^0x64697274ULL);
    if(city_rescan_pending_)h=mix64(h^0x72657363ULL);
    for(Id id:active_ids_)h=mix64(h^id^0xa11ceULL); for(Id id:free_slots_)h=mix64(h^id^0xdeadULL);
    for(size_t i=0;i<mods_.size();++i) { h=mix64(h^mods_[i]->state_hash()^mod_enabled_[i]); for(char c:mods_[i]->name())h=mix64(h^uint8_t(c)); }
    for(size_t i=0;i<chronicle.size();++i) { const auto&e=chronicle.at(i); h=mix64(h^e.tick^(uint64_t(e.type)<<48)^(uint64_t(e.actor)<<16)^e.subject^uint32_t(e.value)^e.origin^(uint64_t(e.x)<<32)^(uint64_t(e.y)<<8)^uint8_t(e.dx)^uint8_t(e.dy)^(uint64_t(e.actor_generation)<<7)^(uint64_t(e.subject_generation)<<19)^(uint64_t(e.other_generation)<<31)); }
    h=mix64(h^chronicle.dropped());h=mix64(h^lore.dropped());for(size_t i=0;i<lore.size();++i){const auto&e=lore.at(i);h=mix64(h^e.tick^(uint64_t(e.type)<<48)^(uint64_t(e.actor)<<16)^e.subject^uint32_t(e.value)^e.origin^(uint64_t(e.x)<<32)^(uint64_t(e.y)<<8)^uint8_t(e.dx)^uint8_t(e.dy)^(uint64_t(e.actor_generation)<<7)^(uint64_t(e.subject_generation)<<19)^(uint64_t(e.other_generation)<<31));}for(size_t i=0;i<presence_count;++i){const auto&r=presence_history[(presence_begin+i)%presence_history_capacity];h=mix64(h^r.tick^(uint64_t(r.agent)<<32)^r.generation^r.from^(uint64_t(r.to)<<16)^uint8_t(r.kind));}h=mix64(h^presence_dropped);
    return h;
}

uint64_t World::grid_hash() const noexcept {
    uint64_t h=mix64(0x677269642d686173ULL^uint64_t(grid.width())^(uint64_t(grid.height())<<32));
    for(size_t mi=0;mi<grid.macro_count();++mi) {
        // Macro mean fields are derived from the micros, so only authoritative
        // micro cell data is hashed; load() recomputes the means.
        const MacroCell& macro=grid.macro_at(uint32_t(mi));
        for(const MicroCell& cell:macro.micros) {
            h=mix64(h^(uint64_t(cell.elevation)<<24)^(uint64_t(cell.detail)<<16)^(uint64_t(cell.base_height)<<8)^cell.block_count);
            for(uint8_t k=0;k<cell.block_count;++k)h=mix64(h^uint64_t(cell.blocks[k])^(uint64_t(k)<<16));
        }
    }
    return h;
}

bool World::save(const std::filesystem::path& path,std::string& error) const {
    std::ofstream out(path,std::ios::binary|std::ios::trunc);if(!out){error="cannot open snapshot for writing";return false;}
    out<<"SIMPLAT22 "<<seed<<' '<<tick<<' '<<width<<' '<<height<<' '<<region_cols<<' '<<region_rows<<' '<<presence_count<<' '<<presence_dropped<<' '<<lore.size()<<' '<<lore.dropped()<<' '<<locations.size()<<' '<<edges.size()<<' '<<agents.size()<<' '<<factions.size()<<' '<<chronicle.size()<<' '<<chronicle.dropped()<<' '<<mods_.size()<<' '<<max_agent_slots_<<' '<<active_ids_.size()<<' '<<free_slots_.size()<<' '<<grid.micro_count()<<' '<<(mod_supplies_intents_?1:0)<<'\n';
    for(auto t:terrain)out<<unsigned(t)<<' ';out<<'\n';
    // World micro layer: one line per macro cell, 100 micros as 6 hex digits
    // each (elevation byte, packed detail byte, terrain surface height byte).
    // Placed blocks are sparse, so they follow in their own BLOCKS section.
    out<<"MICROS "<<grid.macro_count()<<'\n';
    {
        constexpr char hex[]="0123456789abcdef";
        for(size_t mi=0;mi<grid.macro_count();++mi) {
            const MacroCell& macro=grid.macro_at(uint32_t(mi));
            for(const MicroCell& cell:macro.micros) {
                out.put(hex[cell.elevation>>4]);out.put(hex[cell.elevation&0xF]);
                out.put(hex[cell.detail>>4]);out.put(hex[cell.detail&0xF]);
                out.put(hex[cell.base_height>>4]);out.put(hex[cell.base_height&0xF]);
            }
            out<<'\n';
        }
    }
    size_t block_cells=0;
    for(size_t mi=0;mi<grid.macro_count();++mi)for(const MicroCell& cell:grid.macro_at(uint32_t(mi)).micros)if(cell.block_count)++block_cells;
    out<<"BLOCKS "<<block_cells<<'\n';
    for(size_t mi=0;mi<grid.macro_count();++mi) {
        const MacroCell& macro=grid.macro_at(uint32_t(mi));
        for(size_t k=0;k<macro.micros.size();++k) {
            const MicroCell& cell=macro.micros[k];
            if(!cell.block_count)continue;
            out<<mi<<' '<<k<<' '<<unsigned(cell.block_count);
            for(uint8_t b=0;b<cell.block_count;++b)out<<' '<<unsigned(cell.blocks[b]);
            out<<'\n';
        }
    }
    // F4 sections. Empty sections are still written so the byte stream stays
    // deterministic. Cities/suburbs keep stable ids and an `active` flag.
    out<<"CLAY "<<clay_nodes.size()<<'\n';
    for(const ClayNode& node:clay_nodes)out<<node.micro_index<<' '<<node.amount<<'\n';
    out<<"CITIES "<<cities.size()<<'\n';
    for(const City& city:cities) {
        out<<city.id<<' '<<city.center_macro_x<<' '<<city.center_macro_y<<' '<<city.formed_tick<<' '
           <<city.population<<' '<<city.mayor<<' '<<city.probe<<' '<<city.active<<' '
           <<city.missing_since_tick<<' '<<city.cells.size()<<' '<<city.territory.size()<<'\n';
        for(uint32_t cell:city.cells)out<<cell<<' ';out<<'\n';
        for(uint64_t word:city.territory)out<<word<<' ';out<<'\n';
    }
    out<<"SUBURBS "<<suburbs.size()<<'\n';
    for(const Suburb& suburb:suburbs) {
        out<<suburb.id<<' '<<suburb.city<<' '<<suburb.formed_tick<<' '<<suburb.probe<<' '<<suburb.active<<' '
           <<suburb.absent_since_tick<<' '<<suburb.cells.size()<<'\n';
        for(uint32_t cell:suburb.cells)out<<cell<<' ';out<<'\n';
    }
    out<<"CANDIDATES "<<city_candidates_.size()<<'\n';
    for(const CityCandidate& candidate:city_candidates_)out<<candidate.probe<<' '<<candidate.first_tick<<'\n';
    out<<"DIRTY "<<dirty_cells_.size()<<' '<<(city_rescan_pending_?1:0)<<'\n';
    for(uint32_t cell:dirty_cells_)out<<cell<<' ';out<<'\n';
    out<<"SITES "<<construction_sites.size()<<'\n';
    for(const ConstructionSite& site:construction_sites) {
        out<<site.id<<' '<<site.blueprint<<' '<<site.origin_cell<<' '<<site.city<<' '<<site.started_tick<<' '
           <<site.complete<<' '<<site.built_count<<' '<<site.built.size()<<'\n';
        for(uint8_t flag:site.built)out<<unsigned(flag)<<' ';
        out<<'\n';
    }
    for(const auto& l:locations){out<<l.x<<' '<<l.y<<' '<<unsigned(l.specialty)<<' '<<unsigned(l.biome)<<' '<<l.river_nearby<<' '<<unsigned(l.settlement_level)<<' '<<unsigned(l.settlement_progress)<<' '<<l.settlement_x<<' '<<l.settlement_y<<' '<<l.faction_owner;for(auto v:l.resources)out<<' '<<v;for(auto v:l.regen)out<<' '<<v;for(auto v:l.shortage_cooldown)out<<' '<<v;out<<'\n';}
    for(const auto& e:edges)out<<e.from<<' '<<e.to<<' '<<e.cost<<' '<<e.capacity<<' '<<e.hazard<<' '<<e.crossing<<'\n';
    for(const auto& a:agents){out<<a.location<<' '<<a.destination<<' '<<a.travel_origin<<' '<<a.x<<' '<<a.y<<' '<<a.travel_left<<' '<<a.travel_waypoint<<' '<<unsigned(a.travel_axis)<<' '<<int(a.move_dx)<<' '<<int(a.move_dy)<<' '<<a.energy<<' '<<a.age<<' '<<a.zero_energy_ticks<<' '<<a.birth_cooldown<<' '<<a.wounds<<' '<<unsigned(a.core.endurance)<<' '<<unsigned(a.core.intellect)<<' '<<unsigned(a.core.strength)<<' '<<unsigned(a.core.agility)<<' '<<unsigned(a.core.perception)<<' '<<unsigned(a.hunger_phase)<<' '<<unsigned(a.decree_belief)<<' '<<unsigned(a.decree_trust)<<' '<<a.active<<' '<<a.migrating<<' '<<a.generation<<' '<<unsigned(a.traits.greed)<<' '<<unsigned(a.traits.loyalty)<<' '<<unsigned(a.traits.cruelty)<<' '<<unsigned(a.traits.curiosity)<<' '<<unsigned(a.traits.trust)<<' '<<a.faction<<' '<<a.rng;for(auto v:a.inventory)out<<' '<<v;for(auto v:a.items)out<<' '<<v;for(auto v:a.item_quality)out<<' '<<unsigned(v);for(const auto& r:a.relations)out<<' '<<r.peer<<' '<<r.trust<<' '<<r.grudge<<' '<<r.affinity;out<<' '<<unsigned(a.micro_x)<<' '<<unsigned(a.micro_y)<<' '<<unsigned(a.position_height)<<' '<<a.clay<<' '<<a.brick<<' '<<a.fire_timer<<' '<<std::setprecision(9)<<a.micro_fx<<' '<<a.micro_fy<<' '<</*F6*/unsigned(a.faith)<<' '<<unsigned(a.faith_devotion)<<' '<<unsigned(a.faith_doubt)<<' '<<unsigned(a.short_goal)<<' '<<a.goal_target<<' '<<a.dialogue_partner<<' '<<a.dialogue_cooldown<</*F7*/' '<<a.visual_micro_x<<' '<<a.visual_micro_y<<' '<<a.move_progress<<' '<<a.stone;out<<'\n';}
    for(Id id:active_ids_)out<<id<<' ';out<<'\n';for(Id id:free_slots_)out<<id<<' ';out<<'\n';
    for(const auto& f:factions){out<<f.id<<' '<<f.leader<<' '<<f.member_count<<' '<<f.stability<<' '<<f.crisis_cooldown<<' '<<f.raid_cooldown<<' '<<f.decree_cooldown<<' '<<unsigned(f.specialty)<<' '<<unsigned(f.decree)<<' '<<f.active;for(auto v:f.pooled)out<<' '<<v;for(auto v:f.territory)out<<' '<<v;out<<'\n';}
    out<<"SCRATCH\n";for(size_t i=0;i<region_residents_.size();++i)out<<region_residents_[i]<<' '<<region_x_sum_[i]<<' '<<region_y_sum_[i]<<'\n';
    for(size_t i=0;i<presence_count;++i){const auto&r=presence_history[(presence_begin+i)%presence_history_capacity];out<<r.tick<<' '<<r.agent<<' '<<r.generation<<' '<<r.from<<' '<<r.to<<' '<<unsigned(r.kind)<<'\n';}
    for(size_t i=0;i<chronicle.size();++i){const auto&e=chronicle.at(i);out<<e.tick<<' '<<e.type<<' '<<e.actor<<' '<<e.subject<<' '<<e.value<<' '<<e.origin<<' '<<e.x<<' '<<e.y<<' '<<int(e.dx)<<' '<<int(e.dy)<<' '<<e.actor_generation<<' '<<e.subject_generation<<' '<<e.other_generation<<'\n';}
    out<<"LORE\n";for(size_t i=0;i<lore.size();++i){const auto&e=lore.at(i);out<<e.tick<<' '<<e.type<<' '<<e.actor<<' '<<e.subject<<' '<<e.value<<' '<<e.origin<<' '<<e.x<<' '<<e.y<<' '<<int(e.dx)<<' '<<int(e.dy)<<' '<<e.actor_generation<<' '<<e.subject_generation<<' '<<e.other_generation<<'\n';}
    // F8: the mod-state block is an explicit, validated section. It is omitted
    // for a mod-less world so the 0-agent golden snapshot grows by exactly the
    // two-byte intent-flag token in the header.
    if(!mods_.empty()) {
        out<<"MODS "<<mods_.size()<<'\n';
        try{for(const Mod* mod:mods_){out<<mod->name()<<'\n';mod->save_state(out);}}catch(const std::exception&e){error=std::string("mod snapshot hook failed: ")+e.what();return false;}catch(...){error="mod snapshot hook failed: unknown exception";return false;}
    }
    if(!out){error="snapshot write failed";return false;}return true;
}
bool World::load(const std::filesystem::path& path,std::string& error) {
    std::ifstream in(path,std::ios::binary);std::string magic;
    uint64_t s=0,t=0,dropped=0,micro_total=0;size_t nl=0,ne=0,na=0,nf=0,nlog=0,nmods=0,max_slots=0,nactive=0,nfree=0,nhistory=0,nlore=0;uint64_t history_dropped=0,lore_dropped=0;uint16_t ww=0,hh=0,rc=0,rr=0;
    if(!(in>>magic)){error="cannot read snapshot header";return false;}
    if(magic!="SIMPLAT15"&&magic!="SIMPLAT16"&&magic!="SIMPLAT17"&&magic!="SIMPLAT18"&&magic!="SIMPLAT19"&&magic!="SIMPLAT20"&&magic!="SIMPLAT21"&&magic!="SIMPLAT22"){error="unsupported snapshot format '"+magic+"' (expected SIMPLAT15..SIMPLAT22)";return false;}
    const bool has_micro=magic!="SIMPLAT15";
    const bool has_blocks=magic=="SIMPLAT17"||magic=="SIMPLAT18"||magic=="SIMPLAT19"||magic=="SIMPLAT20"||magic=="SIMPLAT21"||magic=="SIMPLAT22";
    const bool has_agent_micro=magic=="SIMPLAT17"||magic=="SIMPLAT18"||magic=="SIMPLAT19"||magic=="SIMPLAT20"||magic=="SIMPLAT21"||magic=="SIMPLAT22";
    const bool has_city_state=magic=="SIMPLAT18"||magic=="SIMPLAT19"||magic=="SIMPLAT20"||magic=="SIMPLAT21"||magic=="SIMPLAT22";
    const bool has_construction=magic=="SIMPLAT19"||magic=="SIMPLAT20"||magic=="SIMPLAT21"||magic=="SIMPLAT22";
    const bool has_faith=magic=="SIMPLAT20"||magic=="SIMPLAT21"||magic=="SIMPLAT22";
    const bool has_visual=magic=="SIMPLAT21"||magic=="SIMPLAT22";
    const bool has_intent=magic=="SIMPLAT22";
    if(!(in>>s>>t>>ww>>hh>>rc>>rr>>nhistory>>history_dropped>>nlore>>lore_dropped>>nl>>ne>>na>>nf>>nlog>>dropped>>nmods>>max_slots>>nactive>>nfree)||nl>max_regions||ne>1000000||na>1000000||nf>32||nlog>EventLog::capacity||nhistory>presence_history_capacity||nlore>EventLog::capacity||nmods!=mods_.size()||max_slots<na||max_slots>1000000||nactive>na||nfree>na||nactive+nfree!=na||uint64_t(ww)*hh>UINT32_MAX||ww<8||hh<8||rc!=(ww+region_size-1)/region_size||rr!=(hh+region_size-1)/region_size||uint64_t(rc)*rr!=nl){error="invalid snapshot header, mod count, or size limit";return false;}
    if(has_micro&&(!(in>>micro_total)||micro_total!=uint64_t(ww)*uint64_t(hh)*micro_per_macro_area)){error="invalid snapshot header: micro cell count mismatch";return false;}
    unsigned mods_intent=0;
    if(has_intent&&(!(in>>mods_intent)||mods_intent>1)){error="invalid snapshot header: bad mod intent flag";return false;}
    World tmp;tmp.block_types_=block_types_;tmp.tool_types_=tool_types_;tmp.block_type_names_=block_type_names_;tmp.tool_type_names_=tool_type_names_;tmp.blueprints_=blueprints_;tmp.kiln_blueprint_=kiln_blueprint_;tmp.brick_block_type_=brick_block_type_;tmp.kiln_block_type_=kiln_block_type_;tmp.faiths_=faiths_;tmp.seed=s;tmp.tick=t;tmp.presence_history=std::make_unique<PresenceRecord[]>(presence_history_capacity);tmp.presence_begin=0;tmp.presence_count=nhistory;tmp.presence_dropped=history_dropped;tmp.width=ww;tmp.height=hh;tmp.region_cols=rc;tmp.region_rows=rr;tmp.terrain.resize(size_t(ww)*hh);tmp.max_agent_slots_=max_slots;tmp.locations.resize(nl);tmp.edges.resize(ne);tmp.agents.resize(na);tmp.factions.resize(nf);tmp.active_ids_.reserve(max_slots);tmp.free_slots_.reserve(max_slots);tmp.newly_dead_.reserve(max_slots);tmp.territory_presence_.resize(32*nl);tmp.region_residents_.resize(nl);tmp.region_x_sum_.resize(nl);tmp.region_y_sum_.resize(nl);tmp.contact_counts_.resize(nl);tmp.contact_offsets_.resize(nl+1);tmp.contact_cursor_.resize(nl);tmp.contact_local_.resize(max_slots);tmp.contact_ids_.resize(max_slots);for(auto&f:tmp.factions)f.territory.resize((nl+63)/64);
    // F4 scratch/city staging for the load path.
    tmp.clay_nodes.reserve(clay_node_limit);tmp.cities.reserve(city_max_cities);tmp.suburbs.reserve(city_max_suburbs);
    tmp.city_candidates_.reserve(city_max_candidates);tmp.dirty_cells_.reserve(city_dirty_capacity);tmp.construction_sites.reserve(construction_max_sites);
    tmp.dirty_bits_.assign((size_t(ww)*size_t(hh)*micro_per_macro_area+63)/64,0);
    tmp.city_scan_bits_.assign((size_t(ww)*size_t(hh)*micro_per_macro_area+63)/64,0);
    tmp.city_flood_marks_.assign(city_bbox_max_cells,0);
    tmp.city_scan_queue_.reserve(city_scan_max_cells);tmp.city_component_.reserve(city_scan_max_cells);
    tmp.city_interior_.reserve(city_bbox_max_cells);tmp.city_flood_queue_.reserve(city_bbox_max_cells);
    for(auto& tile:tmp.terrain){unsigned v;if(!(in>>v)||v>uint8_t(TerrainKind::HerbGrove)){error="invalid terrain data";return false;}tile=TerrainKind(v);}
    if(has_micro) {
        if(uint64_t(ww)*uint64_t(hh)*micro_per_macro_area>max_micro_cells){error="snapshot micro grid exceeds the supported micro cell limit";return false;}
        std::string micro_tag;size_t micro_macros=0;
        if(!(in>>micro_tag)||micro_tag!="MICROS"||!(in>>micro_macros)||micro_macros!=uint64_t(ww)*uint64_t(hh)){error="invalid snapshot: missing or mismatched MICROS section";return false;}
        tmp.grid.resize(ww,hh);
        auto hexval=[](char ch)->int{if(ch>='0'&&ch<='9')return ch-'0';if(ch>='a'&&ch<='f')return ch-'a'+10;if(ch>='A'&&ch<='F')return ch-'A'+10;return -1;};
        const size_t digits=has_blocks?6:4;
        const uint64_t micro_stream=rng_stream_seed(s,RngStreamId::WorldMicro);
        for(size_t mi=0;mi<micro_macros;++mi) {
            std::string row;
            if(!(in>>row)||row.size()!=size_t(micro_per_macro_area)*digits){error="invalid snapshot: truncated or malformed micro cell row";return false;}
            MacroCell& macro=tmp.grid.macro_at(uint32_t(mi));
            const bool city_bias=city_biased_macro(uint16_t(mi%ww),uint16_t(mi/ww));
            uint32_t elevation_sum=0,moisture_sum=0;
            for(size_t k=0;k<micro_per_macro_area;++k) {
                const size_t at=k*digits;
                const int h0=hexval(row[at]),h1=hexval(row[at+1]),h2=hexval(row[at+2]),h3=hexval(row[at+3]);
                if(h0<0||h1<0||h2<0||h3<0){error="invalid snapshot: non-hex micro cell data";return false;}
                MicroCell cell{};
                cell.elevation=uint8_t((h0<<4)|h1);
                cell.detail=uint8_t((h2<<4)|h3);
                if((cell.detail&0x0F)>=micro_terrain_count){error="invalid snapshot: micro terrain value out of range";return false;}
                if(has_blocks) {
                    const int h4=hexval(row[at+4]),h5=hexval(row[at+5]);
                    if(h4<0||h5<0){error="invalid snapshot: non-hex micro height data";return false;}
                    cell.base_height=uint8_t((h4<<4)|h5);
                    if(cell.base_height>15){error="invalid snapshot: micro base height out of range";return false;}
                } else {
                    // v2 predates the heightmap; rebuild the same deterministic
                    // height from the seed, macro cell and micro offset.
                    const uint8_t ux=uint8_t(k%micro_per_macro_axis),uy=uint8_t(k/micro_per_macro_axis);
                    cell.base_height=compute_base_height(micro_terrain(cell),cell.elevation,micro_variation(micro_stream,mi,ux,uy),city_bias);
                }
                macro.micros[k]=cell;
                elevation_sum+=cell.elevation;moisture_sum+=micro_moisture(cell);
            }
            macro.mean_elevation=uint8_t(elevation_sum/micro_per_macro_area);
            macro.mean_moisture=uint8_t(moisture_sum/micro_per_macro_area);
        }
        if(has_blocks) {
            std::string blocks_tag;size_t block_cells=0;
            if(!(in>>blocks_tag)||blocks_tag!="BLOCKS"||!(in>>block_cells)){error="invalid snapshot: missing BLOCKS section";return false;}
            if(block_cells>micro_macros*micro_per_macro_area){error="invalid snapshot: BLOCKS count exceeds the micro cell count";return false;}
            for(size_t i=0;i<block_cells;++i) {
                size_t macro_index=0,micro_offset=0;unsigned count=0;
                if(!(in>>macro_index>>micro_offset>>count)||macro_index>=micro_macros||micro_offset>=size_t(micro_per_macro_area)||count==0||count>micro_block_capacity){error="invalid snapshot: malformed BLOCKS entry";return false;}
                MicroCell& cell=tmp.grid.macro_at(uint32_t(macro_index)).micros[micro_offset];
                for(unsigned b=0;b<count;++b) {
                    unsigned type=0;
                    if(!(in>>type)||type==0||type>tmp.block_types_.size()){error="invalid snapshot: unknown block type in BLOCKS entry";return false;}
                    cell.blocks[b]=uint8_t(type);
                }
                cell.block_count=uint8_t(count);
            }
        }
    } else {
        // v1 -> v2 migration: v1 files predate the micro layer, so synthesize it
        // from the loaded seed and macro terrain with the same pure generator
        // initialize() uses. Old saves therefore gain a valid, deterministic
        // micro layer without changing any macro state or hash.
        try{build_micro_grid(tmp.grid,s,ww,hh,tmp.terrain);}
        catch(const std::exception&e){error=std::string("v1 snapshot migration failed: ")+e.what();return false;}
    }
    tmp.rebuild_kiln_cells();
    // F7 stone outcrops are derived from mountain terrain, never persisted: this
    // keeps v1..v6 migration and every round-trip byte-identical in behaviour.
    tmp.stone_nodes.reserve(stone_node_limit);
    tmp.build_stone_nodes();
    if(has_city_state) {
        std::string tag;size_t count=0;
        if(!(in>>tag)||tag!="CLAY"||!(in>>count)||count>clay_node_limit){error="invalid snapshot: missing or malformed CLAY section";return false;}
        tmp.clay_nodes.resize(count);
        for(ClayNode& node:tmp.clay_nodes) {
            unsigned amount=0;
            if(!(in>>node.micro_index>>amount)||node.micro_index>=tmp.grid.micro_count()||amount==0||amount>0xFFFFu){error="invalid snapshot: malformed CLAY node";return false;}
            node.amount=uint16_t(amount);
        }
        if(!(in>>tag)||tag!="CITIES"||!(in>>count)||count>city_max_cities){error="invalid snapshot: missing or malformed CITIES section";return false;}
        const size_t territory_words=(size_t(ww)*size_t(hh)+63)/64;
        tmp.cities.resize(count);
        for(size_t ci=0;ci<count;++ci) {
            City& city=tmp.cities[ci];
            unsigned center_x=0,center_y=0,mayor=0,probe=0,active=0;size_t cell_count=0,word_count=0;
            if(!(in>>city.id>>center_x>>center_y>>city.formed_tick>>city.population>>mayor>>probe>>active>>city.missing_since_tick>>cell_count>>word_count)){error="invalid snapshot: truncated CITIES entry";return false;}
            if(city.id!=ci||center_x>=ww||center_y>=hh||(mayor!=invalid_id&&mayor>=na)||probe>=tmp.grid.micro_count()||active>1||cell_count>tmp.grid.micro_count()||word_count!=territory_words){error="invalid snapshot: CITIES entry out of range";return false;}
            city.center_macro_x=uint16_t(center_x);city.center_macro_y=uint16_t(center_y);
            city.mayor=Id(mayor);city.probe=uint32_t(probe);city.active=active!=0;
            city.cells.resize(cell_count);
            for(uint32_t& cell:city.cells)if(!(in>>cell)||cell>=tmp.grid.micro_count()){error="invalid snapshot: CITIES cell index out of range";return false;}
            city.territory.resize(word_count);
            for(uint64_t& word:city.territory)if(!(in>>word)){error="invalid snapshot: truncated CITIES territory";return false;}
            std::sort(city.cells.begin(),city.cells.end());
        }
        if(!(in>>tag)||tag!="SUBURBS"||!(in>>count)||count>city_max_suburbs){error="invalid snapshot: missing or malformed SUBURBS section";return false;}
        tmp.suburbs.resize(count);
        for(size_t si=0;si<count;++si) {
            Suburb& suburb=tmp.suburbs[si];
            unsigned city=0,active=0;size_t cell_count=0;
            if(!(in>>suburb.id>>city>>suburb.formed_tick>>suburb.probe>>active>>suburb.absent_since_tick>>cell_count)){error="invalid snapshot: truncated SUBURBS entry";return false;}
            if(suburb.id!=si||(city!=invalid_city&&city>=tmp.cities.size())||suburb.probe>=tmp.grid.micro_count()||active>1||cell_count>tmp.grid.micro_count()){error="invalid snapshot: SUBURBS entry out of range";return false;}
            suburb.city=CityId(city);suburb.active=active!=0;
            suburb.cells.resize(cell_count);
            for(uint32_t& cell:suburb.cells)if(!(in>>cell)||cell>=tmp.grid.micro_count()){error="invalid snapshot: SUBURBS cell index out of range";return false;}
            std::sort(suburb.cells.begin(),suburb.cells.end());
        }
        if(!(in>>tag)||tag!="CANDIDATES"||!(in>>count)||count>city_max_candidates){error="invalid snapshot: missing or malformed CANDIDATES section";return false;}
        tmp.city_candidates_.resize(count);
        for(CityCandidate& candidate:tmp.city_candidates_)
            if(!(in>>candidate.probe>>candidate.first_tick)||candidate.probe>=tmp.grid.micro_count()){error="invalid snapshot: CANDIDATES entry out of range";return false;}
        if(!(in>>tag)||tag!="DIRTY"||!(in>>count)||count>city_dirty_capacity){error="invalid snapshot: missing or malformed DIRTY section";return false;}
        unsigned rescan=0;
        if(!(in>>rescan)||rescan>1){error="invalid snapshot: DIRTY rescan flag out of range";return false;}
        tmp.dirty_cells_.resize(count);
        for(uint32_t& cell:tmp.dirty_cells_) {
            if(!(in>>cell)||cell>=tmp.grid.micro_count()){error="invalid snapshot: DIRTY cell index out of range";return false;}
            bit_set(tmp.dirty_bits_,cell);
        }
        tmp.city_rescan_pending_=rescan!=0;
        if(has_construction) {
            if(!(in>>tag)||tag!="SITES"||!(in>>count)||count>construction_max_sites){error="invalid snapshot: missing or malformed SITES section";return false;}
            tmp.construction_sites.resize(count);
            for(size_t si=0;si<count;++si) {
                ConstructionSite& site=tmp.construction_sites[si];
                unsigned complete=0;size_t cell_count=0;
                if(!(in>>site.id>>site.blueprint>>site.origin_cell>>site.city>>site.started_tick>>complete>>site.built_count>>cell_count)){error="invalid snapshot: truncated SITES entry";return false;}
                if(site.id!=si||site.blueprint>=tmp.blueprints_.size()||site.origin_cell>=tmp.grid.micro_count()||
                   (site.city!=invalid_city&&site.city>=tmp.cities.size())||complete>1||
                   cell_count!=tmp.blueprints_[site.blueprint].cells.size()||site.built_count>cell_count){error="invalid snapshot: SITES entry out of range";return false;}
                site.complete=complete!=0;
                site.built.resize(cell_count);
                uint32_t built=0;
                for(uint8_t& flag:site.built) {
                    unsigned value=0;
                    if(!(in>>value)||value>1){error="invalid snapshot: SITES built flag out of range";return false;}
                    flag=uint8_t(value);built+=value;
                }
                if(built!=site.built_count){error="invalid snapshot: SITES built count mismatch";return false;}
            }
        }
    }
    for(auto& l:tmp.locations){unsigned sp,biome,settlement,progress;if(!(in>>l.x>>l.y>>sp>>biome>>l.river_nearby>>settlement>>progress>>l.settlement_x>>l.settlement_y>>l.faction_owner)||sp>=resource_kind_count||biome>uint8_t(TerrainKind::HerbGrove)||settlement>3||progress>3||(l.faction_owner!=invalid_id&&l.faction_owner>=nf)){error="invalid location data";return false;}l.specialty=uint8_t(sp);l.biome=TerrainKind(biome);l.settlement_level=uint8_t(settlement);l.settlement_progress=uint8_t(progress);for(auto&v:l.resources)if(!(in>>v)){error="truncated resources";return false;}for(auto&v:l.regen)if(!(in>>v)){error="truncated regeneration";return false;}for(auto&v:l.shortage_cooldown)if(!(in>>v)){error="truncated shortage cooldown";return false;}}
    for(auto&e:tmp.edges)if(!(in>>e.from>>e.to>>e.cost>>e.capacity>>e.hazard>>e.crossing)||e.from>=nl||e.to>=nl){error="invalid edge data";return false;}
    std::sort(tmp.edges.begin(),tmp.edges.end(),[](const Edge&a,const Edge&b){return a.from<b.from||(a.from==b.from&&a.to<b.to);});tmp.edge_offsets_.assign(nl+1,0);for(const auto&e:tmp.edges)++tmp.edge_offsets_[size_t(e.from)+1];for(size_t i=1;i<tmp.edge_offsets_.size();++i)tmp.edge_offsets_[i]+=tmp.edge_offsets_[i-1];
    for(auto&a:tmp.agents){int dx,dy;unsigned axis,hunger,belief,belief_trust,migrating,endurance,intellect,strength,agility,perception,greed,loyalty,cruelty,curiosity,trust;if(!(in>>a.location>>a.destination>>a.travel_origin>>a.x>>a.y>>a.travel_left>>a.travel_waypoint>>axis>>dx>>dy>>a.energy>>a.age>>a.zero_energy_ticks>>a.birth_cooldown>>a.wounds>>endurance>>intellect>>strength>>agility>>perception>>hunger>>belief>>belief_trust>>a.active>>migrating>>a.generation>>greed>>loyalty>>cruelty>>curiosity>>trust>>a.faction>>a.rng)||a.location>=nl||a.x>=ww||a.y>=hh||(a.destination!=invalid_id&&a.destination>=nl)||(a.faction!=invalid_id&&a.faction>=nf)||belief>3||belief_trust>100||migrating>1){error="invalid agent data";return false;}a.move_dx=int8_t(dx);a.move_dy=int8_t(dy);a.travel_axis=uint8_t(axis);a.core={uint8_t(endurance),uint8_t(intellect),uint8_t(strength),uint8_t(agility),uint8_t(perception)};a.hunger_phase=uint8_t(hunger);a.decree_belief=uint8_t(belief);a.decree_trust=uint8_t(belief_trust);a.migrating=migrating!=0;a.traits={uint8_t(greed),uint8_t(loyalty),uint8_t(cruelty),uint8_t(curiosity),uint8_t(trust)};for(auto&v:a.inventory)if(!(in>>v)){error="truncated inventory";return false;}for(auto&v:a.items)if(!(in>>v)){error="truncated items";return false;}for(auto&v:a.item_quality){unsigned q;if(!(in>>q)){error="truncated item quality";return false;}v=uint8_t(q);}for(auto&r:a.relations)if(!(in>>r.peer>>r.trust>>r.grudge>>r.affinity)){error="truncated relations";return false;}
        unsigned micro_x=5,micro_y=5,position_height=0,clay=0,brick=0,fire=0;
        float micro_fx=0.5f,micro_fy=0.5f;
        unsigned faith=255,devotion=0,doubt=0,goal=0,goal_target=0,partner=invalid_id,cooldown=0;
        unsigned stone=0;
        float visual_x=0.f,visual_y=0.f,progress=1.f;
        if(has_agent_micro&&!(in>>micro_x>>micro_y>>position_height)){error="truncated agent micro state";return false;}
        if(has_city_state&&!(in>>clay>>brick>>fire)){error="truncated agent material state";return false;}
        if(has_construction&&!(in>>micro_fx>>micro_fy)){error="truncated agent sub-cell position";return false;}
        if(has_faith&&!(in>>faith>>devotion>>doubt>>goal>>goal_target>>partner>>cooldown)){error="truncated agent faith state";return false;}
        if(has_visual&&!(in>>visual_x>>visual_y>>progress>>stone)){error="truncated agent visual state (v7)";return false;}
        if(micro_x>=micro_per_macro_axis||micro_y>=micro_per_macro_axis||position_height>15+micro_block_capacity||
           clay>clay_inventory_cap||brick>clay_inventory_cap||fire>brick_fire_ticks||
           !std::isfinite(micro_fx)||!std::isfinite(micro_fy)||micro_fx<0.f||micro_fx>=1.f||micro_fy<0.f||micro_fy>=1.f||
           (faith!=255&&size_t(faith)>=tmp.faiths_.size())||devotion>100||doubt>100||goal>=uint8_t(ShortGoal::Count)||
           (partner!=invalid_id&&partner>=na)){error="invalid agent micro state";return false;}
        if(has_visual&&(!std::isfinite(visual_x)||!std::isfinite(visual_y)||!std::isfinite(progress)||
           progress<0.f||progress>1.f||stone>stone_inventory_cap))
            {error="invalid agent visual state (v7)";return false;}
        a.clay=uint16_t(clay);a.brick=uint16_t(brick);a.fire_timer=uint16_t(fire);
        a.stone=uint16_t(stone);
        a.micro_fx=micro_fx;a.micro_fy=micro_fy;
        a.faith=uint8_t(faith);a.faith_devotion=uint8_t(devotion);a.faith_doubt=uint8_t(doubt);
        a.short_goal=uint8_t(goal);a.goal_target=goal_target;a.dialogue_partner=Id(partner);a.dialogue_cooldown=uint16_t(cooldown);
        a.micro_x=uint8_t(micro_x);a.micro_y=uint8_t(micro_y);
        if(has_agent_micro)a.position_height=uint8_t(position_height);
        else if(!tmp.grid.empty()&&a.x<ww&&a.y<hh)a.position_height=micro_surface_height(tmp.grid.micro_at(uint32_t(a.y)*ww+a.x,a.micro_x,a.micro_y));
        if(has_visual) {
            a.visual_micro_x=visual_x;a.visual_micro_y=visual_y;a.move_progress=progress;
            // The leg origin is rendering-only and not persisted: restart it from
            // the saved drawn position so a mid-leg reload keeps gliding.
            a.visual_from_x=visual_x;a.visual_from_y=visual_y;
        } else {
            // v1..v6 migration: the visual position is the authoritative cell.
            sync_visual(a);
        }
    }
    std::vector<uint8_t> seen(na);for(size_t i=0;i<nactive;++i){Id id;if(!(in>>id)||id>=na||seen[id]||!tmp.agents[id].active){error="invalid active slot list";return false;}seen[id]=1;tmp.active_ids_.push_back(id);}for(size_t i=0;i<nfree;++i){Id id;if(!(in>>id)||id>=na||seen[id]||tmp.agents[id].active){error="invalid free slot list";return false;}seen[id]=1;tmp.free_slots_.push_back(id);}
    for(auto&f:tmp.factions){unsigned sp,decree;if(!(in>>f.id>>f.leader>>f.member_count>>f.stability>>f.crisis_cooldown>>f.raid_cooldown>>f.decree_cooldown>>sp>>decree>>f.active)||f.id>=nf||(f.leader!=invalid_id&&f.leader>=na)||sp>=resource_kind_count||decree>3){error="invalid faction data";return false;}f.specialty=uint8_t(sp);f.decree=uint8_t(decree);for(auto&v:f.pooled)if(!(in>>v)){error="truncated faction pool";return false;}for(auto&v:f.territory)if(!(in>>v)){error="truncated faction territory";return false;}}
    {std::string tag;if(!(in>>tag)||tag!="SCRATCH"){error="missing regional simulation state";return false;}for(size_t i=0;i<nl;++i)if(!(in>>tmp.region_residents_[i]>>tmp.region_x_sum_[i]>>tmp.region_y_sum_[i])){error="truncated regional simulation state";return false;}}
    for(size_t i=0;i<nhistory;++i){auto&r=tmp.presence_history[i];unsigned kind;if(!(in>>r.tick>>r.agent>>r.generation>>r.from>>r.to>>kind)||kind>uint8_t(PresenceKind::Change)){error="invalid presence history";return false;}r.kind=PresenceKind(kind);}
    std::vector<Event> log(nlog);for(auto&e:log){int dx,dy;if(!(in>>e.tick>>e.type>>e.actor>>e.subject>>e.value>>e.origin>>e.x>>e.y>>dx>>dy>>e.actor_generation>>e.subject_generation>>e.other_generation)){error="truncated chronicle";return false;}e.dx=int8_t(dx);e.dy=int8_t(dy);}tmp.chronicle.restore(log.data(),log.size(),dropped);
    std::string lore_tag;if(!(in>>lore_tag)||lore_tag!="LORE"){error="missing lore history";return false;}std::vector<Event> lore_events(nlore);for(auto&e:lore_events){int dx,dy;if(!(in>>e.tick>>e.type>>e.actor>>e.subject>>e.value>>e.origin>>e.x>>e.y>>dx>>dy>>e.actor_generation>>e.subject_generation>>e.other_generation)){error="truncated lore history";return false;}e.dx=int8_t(dx);e.dy=int8_t(dy);}tmp.lore.restore(lore_events.data(),lore_events.size(),lore_dropped);
    tmp.mods_=mods_;tmp.mod_enabled_=mod_enabled_;tmp.components_=components_;tmp.actions_=actions_;tmp.mod_errors_=mod_errors_;tmp.action_callbacks_=action_callbacks_;tmp.action_owners_=action_owners_;
    tmp.mod_intents_enabled_=mod_intents_enabled_;tmp.mod_supplies_intents_=(mods_intent!=0)&&!mods_.empty();
    if(has_intent&&!mods_.empty()){std::string mods_tag;size_t mods_written=0;if(!(in>>mods_tag)||mods_tag!="MODS"||!(in>>mods_written)||mods_written!=mods_.size()){error="invalid snapshot: missing or malformed MODS section";return false;}}
    try{for(Mod* mod:mods_){std::string name;if(!(in>>name)||name!=mod->name()||!mod->load_state(in)){error="snapshot mod state mismatch or invalid state: "+std::string(mod->name());return false;}}}catch(const std::exception&e){error=std::string("mod restore hook failed: ")+e.what();return false;}catch(...){error="mod restore hook failed: unknown exception";return false;}
    tmp.policies_=policies_;tmp.policy_names_=policy_names_;tmp.kiln_block_type_=kiln_block_type_;tmp.blueprints_=blueprints_;tmp.kiln_blueprint_=kiln_blueprint_;tmp.brick_block_type_=brick_block_type_;tmp.kiln_block_type_=kiln_block_type_;tmp.faiths_=faiths_;
    if(!has_city_state) {
        // v1/v2/v3 -> v4 migration. Clay is a pure function of seed/terrain; the
        // ring/suburb state is rebuilt silently from the stored blocks. The
        // migration never reinterprets macro/agent/faction/event/mod state.
        tmp.build_clay_nodes();
        tmp.rebuild_city_state_from_blocks(false,true);
    }
    *this=std::move(tmp);return true;
}

}
