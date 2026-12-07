#include "sim/engine.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <exception>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>

namespace sim {
uint64_t mix64(uint64_t x) noexcept {
    x += 0x9e3779b97f4a7c15ULL; x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL; return x ^ (x >> 31);
}
EventLog::EventLog():events_(std::make_unique<Event[]>(capacity)){}
void EventLog::push(const Event& e) noexcept {
    if(size_<capacity) { events_[(begin_+size_)%capacity]=e; ++size_; }
    else { events_[begin_]=e; begin_=(begin_+1)%capacity; ++dropped_; }
}
const Event& EventLog::at(size_t i) const noexcept { return events_[(begin_+i)%capacity]; }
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
    WorldRegistrar(std::vector<std::string>& components,std::vector<std::string>& actions,std::vector<ActionCallback>& callbacks,std::vector<size_t>& owners,size_t owner)
        :components_(components),actions_(actions),callbacks_(callbacks),owners_(owners),owner_(owner){}
    bool add_component(std::string_view id) override { return add(components_,id); }
    bool add_action(std::string_view id,ActionCallback callback) override {
        if(!add(actions_,id))return false;
        callbacks_.push_back(std::move(callback)); owners_.push_back(owner_); return true;
    }
private:
    static bool add(std::vector<std::string>& list,std::string_view id) {
        if(id.empty()||std::find(list.begin(),list.end(),id)!=list.end()) return false;
        list.emplace_back(id); return true;
    }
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
}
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
        case EventType::FactionFormed:case EventType::FactionDestroyed:case EventType::FactionAttack:case EventType::FactionCrisis:case EventType::FactionDecree:case EventType::Propaganda:case EventType::Migration:case EventType::Defection:case EventType::LeaderChanged:case EventType::Birth:case EventType::Death:case EventType::Kill:case EventType::Theft:case EventType::Trade:case EventType::Shortage:case EventType::Craft:case EventType::TerritoryChanged:case EventType::SettlementFounded:case EventType::SettlementGrew:case EventType::SettlementAbandoned:lore.push(event);break;
        default:break;
    }
}

void World::initialize(uint64_t s,uint32_t n,uint16_t world_width,uint16_t world_height) {
    width=std::max<uint16_t>(world_width,8); height=std::max<uint16_t>(world_height,8);
    seed=s; tick=0; region_cols=uint16_t((width+region_size-1)/region_size); region_rows=uint16_t((height+region_size-1)/region_size);
    const uint64_t requested_regions=uint64_t(region_cols)*region_rows;
    if(requested_regions>max_regions) throw std::invalid_argument("world creates too many regions (maximum 65,536)");
    locations.clear(); edges.clear(); agents.clear(); factions.clear(); chronicle=EventLog{};lore=EventLog{}; terrain.assign(size_t(width)*height,TerrainKind::Plains);presence_history=std::make_unique<PresenceRecord[]>(presence_history_capacity);presence_begin=presence_count=0;presence_dropped=0;
    active_ids_.clear(); free_slots_.clear(); newly_dead_.clear(); territory_presence_.clear();
    mod_errors_.clear(); components_.clear(); actions_.clear(); mod_enabled_.clear();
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
    for(Id i=0;i<region_count;++i){Location& l=locations[i];std::array<uint16_t,7> local{};const int x0=int(region_x(i))*region_size,y0=int(region_y(i))*region_size,x1=std::min<int>(width,x0+region_size),y1=std::min<int>(height,y0+region_size);for(int y=y0;y<y1;++y)for(int x=x0;x<x1;++x)++local[size_t(terrain[size_t(y)*width+x])];size_t dominant=0;for(size_t k=1;k<local.size();++k)if(local[k]>local[dominant])dominant=k;l.biome=TerrainKind(dominant);l.specialty=l.biome==TerrainKind::Mountain||l.biome==TerrainKind::OreVein?uint8_t(ResourceKind::Ore):(l.biome==TerrainKind::Forest?uint8_t(ResourceKind::Timber):(l.biome==TerrainKind::HerbGrove?uint8_t(ResourceKind::Herbs):uint8_t((mix64(s+i)>>16)%resource_kind_count)));
        const uint64_t h=mix64(s^uint64_t(i)*0xd1b54a32d192ed03ULL);for(size_t k=0;k<resource_kind_count;++k){const uint32_t base=k==size_t(ResourceKind::Food)?700U:(k==l.specialty?800U:180U);l.resources[k]=base+uint32_t((h>>(k*7))%400U);l.regen[k]=uint16_t(k==size_t(ResourceKind::Food)?12U+(h%5):k==size_t(ResourceKind::Ore)?(l.biome==TerrainKind::Mountain||l.biome==TerrainKind::OreVein?4U:1U):k==size_t(ResourceKind::Timber)?(l.biome==TerrainKind::Forest?5U:1U):(l.biome==TerrainKind::HerbGrove?4U:2U));}if(l.river_nearby){++l.regen[size_t(ResourceKind::Food)];++l.regen[size_t(ResourceKind::Herbs)];}}
    for(Id i=0;i<region_count;++i){const uint16_t x=region_x(i),y=region_y(i);if(x+1<region_cols){const uint16_t row_height=uint16_t(std::min<int>(region_size,height-y*region_size));const uint16_t crossing=uint16_t(std::min<int>(8,row_height-1));edges.push_back({i,Id(i+1),uint16_t(1+(i%3)),24,uint16_t(locations[i].biome==TerrainKind::Mountain?3:0),crossing});}if(y+1<region_rows){const uint16_t crossing=0;edges.push_back({i,Id(i+region_cols),uint16_t(2+(i%2)),24,uint16_t(locations[i].biome==TerrainKind::Mountain?3:0),crossing});}}
    const size_t forward=edges.size(); for(size_t i=0;i<forward;++i){const Edge e=edges[i];edges.push_back({e.to,e.from,e.cost,e.capacity,e.hazard,e.crossing});}
    std::sort(edges.begin(),edges.end(),[](const Edge&a,const Edge&b){return a.from<b.from||(a.from==b.from&&a.to<b.to);});
    edge_offsets_.assign(region_count+1,0);for(const auto&e:edges)++edge_offsets_[size_t(e.from)+1];for(size_t i=1;i<edge_offsets_.size();++i)edge_offsets_[i]+=edge_offsets_[i-1];
    const size_t hub_count=std::min({size_t(16),locations.size(),std::max<size_t>(1,(size_t(n)+31)/32)});std::vector<Id> spawn_hubs;spawn_hubs.reserve(hub_count);
    for(size_t h=0;h<hub_count;++h){Id candidate=Id(mix64(s^uint64_t(h)*0xd1b54a32d192ed03ULL)%locations.size());while(std::find(spawn_hubs.begin(),spawn_hubs.end(),candidate)!=spawn_hubs.end())candidate=Id((candidate+1)%locations.size());spawn_hubs.push_back(candidate);}
    for(uint32_t i=0;i<n;++i){Agent a{};const uint64_t h=mix64(s+uint64_t(i)*0x9e3779b97f4a7c15ULL);a.location=spawn_hubs[i%hub_count];a.rng=mix64(s^(uint64_t(i)<<1));const int x0=int(region_x(a.location))*region_size,y0=int(region_y(a.location))*region_size;a.x=uint16_t(x0+(h>>8)%std::max<int>(1,std::min<int>(region_size,width-x0)));a.y=uint16_t(y0+(h>>20)%std::max<int>(1,std::min<int>(region_size,height-y0)));a.energy=70+int32_t((h>>32)%36);a.age=uint16_t(18+(h>>40)%48);a.core={uint8_t(25+(h>>48)%51),uint8_t(25+(h>>16)%51),uint8_t(25+(h>>24)%51),uint8_t(25+(h>>32)%51),uint8_t(25+(h>>40)%51)};a.traits={uint8_t(h%101),uint8_t((h>>7)%101),uint8_t((h>>14)%101),uint8_t((h>>21)%101),uint8_t((h>>28)%101)};for(auto&r:a.relations)r.peer=invalid_id;agents.push_back(a);active_ids_.push_back(i);}
    std::fill(region_residents_.begin(),region_residents_.end(),0);std::fill(region_x_sum_.begin(),region_x_sum_.end(),0);std::fill(region_y_sum_.begin(),region_y_sum_.end(),0);for(Id id:active_ids_){const auto&a=agents[id];++region_residents_[a.location];region_x_sum_[a.location]+=a.x;region_y_sum_[a.location]+=a.y;}
    capture_presence_snapshot(0);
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
    try { WorldRegistrar registrar(components_,actions_,action_callbacks_,action_owners_,mods_.size()-1); mod.on_register(registrar); mod.on_attach(*this,uint32_t(agents.size())); }
    catch(const std::exception& e) { mod_enabled_.back()=0; mod_errors_.push_back(std::string(mod.name())+" initialization failed: "+e.what()); }
    catch(...) { mod_enabled_.back()=0; mod_errors_.push_back(std::string(mod.name())+" initialization failed: unknown exception"); }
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
    if(action>=action_callbacks_.size()||!action_callbacks_[action]||actor>=agents.size()||!agents[actor].active)return false;
    const size_t owner=action_owners_[action]; if(owner>=mods_.size()||!mod_enabled_[owner])return false;
    try { action_callbacks_[action](*this,actor,target,argument); return true; }
    catch(const std::exception& e) { mod_enabled_[owner]=0; mod_errors_.push_back(std::string(mods_[owner]->name())+" action failed: "+e.what()); chronicle.push({tick,uint16_t(EventType::ModError),Id(owner),invalid_id,0,invalid_id,0,0,0,0}); }
    catch(...) { mod_enabled_[owner]=0; mod_errors_.push_back(std::string(mods_[owner]->name())+" action failed: unknown exception"); chronicle.push({tick,uint16_t(EventType::ModError),Id(owner),invalid_id,0,invalid_id,0,0,0,0}); }
    return false;
}
Id World::spawn_agent(const Agent& template_agent,Id parent_a,Id parent_b) {
    if(active_ids_.size()>=max_agent_slots_)return invalid_id;
    Id id; uint32_t generation=1;
    if(!free_slots_.empty()) { id=free_slots_.back(); free_slots_.pop_back(); generation=agents[id].generation+1; }
    else { if(agents.size()>=max_agent_slots_)return invalid_id; id=Id(agents.size()); }
    Agent child=template_agent; child.active=true; child.generation=generation; child.destination=child.travel_origin=invalid_id;
    child.travel_left=0; child.move_dx=child.move_dy=0; child.zero_energy_ticks=0; child.hunger_phase=0;
    child.rng=mix64(seed^(uint64_t(id)<<32)^(uint64_t(generation)<<8)^tick);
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

void World::step(uint32_t count) {
    for(uint32_t frame=0;frame<count;++frame) {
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
            if(tick>0&&tick%160==0&&a.inventory[size_t(ResourceKind::Food)]>24)a.inventory[size_t(ResourceKind::Food)]-=uint16_t(std::max(1,a.inventory[size_t(ResourceKind::Food)]/16));
            if(a.wounds&&tick%48==0) { if(a.items[size_t(ItemKind::Medicine)]){--a.items[size_t(ItemKind::Medicine)];a.wounds=uint16_t(a.wounds>12?a.wounds-12:0);}else --a.wounds; }
            if(a.wounds>=10&&tick%10==0&&a.energy>0&&a.core.endurance<45)--a.energy;
            if(a.energy<56&&a.location<locations.size()&&locations[a.location].resources[size_t(ResourceKind::Food)]){--locations[a.location].resources[size_t(ResourceKind::Food)];a.energy=std::min(80+int(a.core.endurance)/2,a.energy+14);}
            if(a.energy<62&&a.items[size_t(ItemKind::Ration)]) { --a.items[size_t(ItemKind::Ration)];a.energy=std::min(80+int(a.core.endurance)/2,a.energy+18); }
            if(a.energy<68&&a.inventory[size_t(ResourceKind::Food)]) { --a.inventory[size_t(ResourceKind::Food)]; a.energy=std::min(80+int(a.core.endurance)/2,a.energy+9); }
            if(a.energy<42&&a.inventory[size_t(ResourceKind::Herbs)]) { --a.inventory[size_t(ResourceKind::Herbs)]; a.energy=std::min(80+int(a.core.endurance)/2,a.energy+14); }
            a.rng=mix64(a.rng); const uint32_t roll=uint32_t(a.rng>>32);
            if(a.destination!=invalid_id) move_one_tile(a,tick,i,*this);
            else {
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
                    const uint16_t oldx=a.x,oldy=a.y;const uint16_t nx=uint16_t(std::clamp(int(a.x)+int((roll>>8)%3)-1,min_x,std::min<int>(width,min_x+region_size)-1));const uint16_t ny=uint16_t(std::clamp(int(a.y)+int((roll>>11)%3)-1,min_y,std::min<int>(height,min_y+region_size)-1));if(terrain_at(nx,ny)!=TerrainKind::River){a.x=nx;a.y=ny;}else{a.x=oldx;a.y=oldy;}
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
            craft_agent(*this,i,roll);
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
    }
    for(const auto& f:factions) { h=mix64(h^(uint64_t(f.id)<<32)^f.leader^f.member_count^f.specialty^uint64_t(f.active)^(uint64_t(f.decree)<<4)^(uint64_t(f.stability)<<8)^(uint64_t(f.crisis_cooldown)<<24)^(uint64_t(f.raid_cooldown)<<40)^(uint64_t(f.decree_cooldown)<<48)); for(auto v:f.pooled)h=mix64(h^v);for(auto v:f.territory)h=mix64(h^v); }
    for(Id id:active_ids_)h=mix64(h^id^0xa11ceULL); for(Id id:free_slots_)h=mix64(h^id^0xdeadULL);
    for(size_t i=0;i<mods_.size();++i) { h=mix64(h^mods_[i]->state_hash()^mod_enabled_[i]); for(char c:mods_[i]->name())h=mix64(h^uint8_t(c)); }
    for(size_t i=0;i<chronicle.size();++i) { const auto&e=chronicle.at(i); h=mix64(h^e.tick^(uint64_t(e.type)<<48)^(uint64_t(e.actor)<<16)^e.subject^uint32_t(e.value)^e.origin^(uint64_t(e.x)<<32)^(uint64_t(e.y)<<8)^uint8_t(e.dx)^uint8_t(e.dy)^(uint64_t(e.actor_generation)<<7)^(uint64_t(e.subject_generation)<<19)^(uint64_t(e.other_generation)<<31)); }
    h=mix64(h^chronicle.dropped());h=mix64(h^lore.dropped());for(size_t i=0;i<lore.size();++i){const auto&e=lore.at(i);h=mix64(h^e.tick^(uint64_t(e.type)<<48)^(uint64_t(e.actor)<<16)^e.subject^uint32_t(e.value)^e.origin^(uint64_t(e.x)<<32)^(uint64_t(e.y)<<8)^uint8_t(e.dx)^uint8_t(e.dy)^(uint64_t(e.actor_generation)<<7)^(uint64_t(e.subject_generation)<<19)^(uint64_t(e.other_generation)<<31));}for(size_t i=0;i<presence_count;++i){const auto&r=presence_history[(presence_begin+i)%presence_history_capacity];h=mix64(h^r.tick^(uint64_t(r.agent)<<32)^r.generation^r.from^(uint64_t(r.to)<<16)^uint8_t(r.kind));}h=mix64(h^presence_dropped);
    return h;
}

bool World::save(const std::filesystem::path& path,std::string& error) const {
    std::ofstream out(path,std::ios::binary|std::ios::trunc);if(!out){error="cannot open snapshot for writing";return false;}
    out<<"SIMPLAT15 "<<seed<<' '<<tick<<' '<<width<<' '<<height<<' '<<region_cols<<' '<<region_rows<<' '<<presence_count<<' '<<presence_dropped<<' '<<lore.size()<<' '<<lore.dropped()<<' '<<locations.size()<<' '<<edges.size()<<' '<<agents.size()<<' '<<factions.size()<<' '<<chronicle.size()<<' '<<chronicle.dropped()<<' '<<mods_.size()<<' '<<max_agent_slots_<<' '<<active_ids_.size()<<' '<<free_slots_.size()<<'\n';
    for(auto t:terrain)out<<unsigned(t)<<' ';out<<'\n';
    for(const auto& l:locations){out<<l.x<<' '<<l.y<<' '<<unsigned(l.specialty)<<' '<<unsigned(l.biome)<<' '<<l.river_nearby<<' '<<unsigned(l.settlement_level)<<' '<<unsigned(l.settlement_progress)<<' '<<l.settlement_x<<' '<<l.settlement_y<<' '<<l.faction_owner;for(auto v:l.resources)out<<' '<<v;for(auto v:l.regen)out<<' '<<v;for(auto v:l.shortage_cooldown)out<<' '<<v;out<<'\n';}
    for(const auto& e:edges)out<<e.from<<' '<<e.to<<' '<<e.cost<<' '<<e.capacity<<' '<<e.hazard<<' '<<e.crossing<<'\n';
    for(const auto& a:agents){out<<a.location<<' '<<a.destination<<' '<<a.travel_origin<<' '<<a.x<<' '<<a.y<<' '<<a.travel_left<<' '<<a.travel_waypoint<<' '<<unsigned(a.travel_axis)<<' '<<int(a.move_dx)<<' '<<int(a.move_dy)<<' '<<a.energy<<' '<<a.age<<' '<<a.zero_energy_ticks<<' '<<a.birth_cooldown<<' '<<a.wounds<<' '<<unsigned(a.core.endurance)<<' '<<unsigned(a.core.intellect)<<' '<<unsigned(a.core.strength)<<' '<<unsigned(a.core.agility)<<' '<<unsigned(a.core.perception)<<' '<<unsigned(a.hunger_phase)<<' '<<unsigned(a.decree_belief)<<' '<<unsigned(a.decree_trust)<<' '<<a.active<<' '<<a.migrating<<' '<<a.generation<<' '<<unsigned(a.traits.greed)<<' '<<unsigned(a.traits.loyalty)<<' '<<unsigned(a.traits.cruelty)<<' '<<unsigned(a.traits.curiosity)<<' '<<unsigned(a.traits.trust)<<' '<<a.faction<<' '<<a.rng;for(auto v:a.inventory)out<<' '<<v;for(auto v:a.items)out<<' '<<v;for(auto v:a.item_quality)out<<' '<<unsigned(v);for(const auto& r:a.relations)out<<' '<<r.peer<<' '<<r.trust<<' '<<r.grudge<<' '<<r.affinity;out<<'\n';}
    for(Id id:active_ids_)out<<id<<' ';out<<'\n';for(Id id:free_slots_)out<<id<<' ';out<<'\n';
    for(const auto& f:factions){out<<f.id<<' '<<f.leader<<' '<<f.member_count<<' '<<f.stability<<' '<<f.crisis_cooldown<<' '<<f.raid_cooldown<<' '<<f.decree_cooldown<<' '<<unsigned(f.specialty)<<' '<<unsigned(f.decree)<<' '<<f.active;for(auto v:f.pooled)out<<' '<<v;for(auto v:f.territory)out<<' '<<v;out<<'\n';}
    out<<"SCRATCH\n";for(size_t i=0;i<region_residents_.size();++i)out<<region_residents_[i]<<' '<<region_x_sum_[i]<<' '<<region_y_sum_[i]<<'\n';
    for(size_t i=0;i<presence_count;++i){const auto&r=presence_history[(presence_begin+i)%presence_history_capacity];out<<r.tick<<' '<<r.agent<<' '<<r.generation<<' '<<r.from<<' '<<r.to<<' '<<unsigned(r.kind)<<'\n';}
    for(size_t i=0;i<chronicle.size();++i){const auto&e=chronicle.at(i);out<<e.tick<<' '<<e.type<<' '<<e.actor<<' '<<e.subject<<' '<<e.value<<' '<<e.origin<<' '<<e.x<<' '<<e.y<<' '<<int(e.dx)<<' '<<int(e.dy)<<' '<<e.actor_generation<<' '<<e.subject_generation<<' '<<e.other_generation<<'\n';}
    out<<"LORE\n";for(size_t i=0;i<lore.size();++i){const auto&e=lore.at(i);out<<e.tick<<' '<<e.type<<' '<<e.actor<<' '<<e.subject<<' '<<e.value<<' '<<e.origin<<' '<<e.x<<' '<<e.y<<' '<<int(e.dx)<<' '<<int(e.dy)<<' '<<e.actor_generation<<' '<<e.subject_generation<<' '<<e.other_generation<<'\n';}
    try{for(const Mod* mod:mods_){out<<mod->name()<<'\n';mod->save_state(out);}}catch(const std::exception&e){error=std::string("mod snapshot hook failed: ")+e.what();return false;}catch(...){error="mod snapshot hook failed: unknown exception";return false;}
    if(!out){error="snapshot write failed";return false;}return true;
}
bool World::load(const std::filesystem::path& path,std::string& error) {
    std::ifstream in(path,std::ios::binary);std::string magic;uint64_t s,t,dropped;size_t nl,ne,na,nf,nlog,nmods,max_slots,nactive,nfree,nhistory,nlore;uint64_t history_dropped,lore_dropped;uint16_t ww,hh,rc,rr;
    if(!(in>>magic>>s>>t>>ww>>hh>>rc>>rr>>nhistory>>history_dropped>>nlore>>lore_dropped>>nl>>ne>>na>>nf>>nlog>>dropped>>nmods>>max_slots>>nactive>>nfree)||magic!="SIMPLAT15"||nl>max_regions||ne>1000000||na>1000000||nf>32||nlog>EventLog::capacity||nhistory>presence_history_capacity||nlore>EventLog::capacity||nmods!=mods_.size()||max_slots<na||max_slots>1000000||nactive>na||nfree>na||nactive+nfree!=na||uint64_t(ww)*hh>UINT32_MAX||ww<8||hh<8||rc!=(ww+region_size-1)/region_size||rr!=(hh+region_size-1)/region_size||uint64_t(rc)*rr!=nl){error="invalid snapshot header, mod count, or size limit";return false;}
    World tmp;tmp.seed=s;tmp.tick=t;tmp.presence_history=std::make_unique<PresenceRecord[]>(presence_history_capacity);tmp.presence_begin=0;tmp.presence_count=nhistory;tmp.presence_dropped=history_dropped;tmp.width=ww;tmp.height=hh;tmp.region_cols=rc;tmp.region_rows=rr;tmp.terrain.resize(size_t(ww)*hh);tmp.max_agent_slots_=max_slots;tmp.locations.resize(nl);tmp.edges.resize(ne);tmp.agents.resize(na);tmp.factions.resize(nf);tmp.active_ids_.reserve(max_slots);tmp.free_slots_.reserve(max_slots);tmp.newly_dead_.reserve(max_slots);tmp.territory_presence_.resize(32*nl);tmp.region_residents_.resize(nl);tmp.region_x_sum_.resize(nl);tmp.region_y_sum_.resize(nl);tmp.contact_counts_.resize(nl);tmp.contact_offsets_.resize(nl+1);tmp.contact_cursor_.resize(nl);tmp.contact_local_.resize(max_slots);tmp.contact_ids_.resize(max_slots);for(auto&f:tmp.factions)f.territory.resize((nl+63)/64);
    for(auto& tile:tmp.terrain){unsigned v;if(!(in>>v)||v>uint8_t(TerrainKind::HerbGrove)){error="invalid terrain data";return false;}tile=TerrainKind(v);}
    for(auto& l:tmp.locations){unsigned sp,biome,settlement,progress;if(!(in>>l.x>>l.y>>sp>>biome>>l.river_nearby>>settlement>>progress>>l.settlement_x>>l.settlement_y>>l.faction_owner)||sp>=resource_kind_count||biome>uint8_t(TerrainKind::HerbGrove)||settlement>3||progress>3||(l.faction_owner!=invalid_id&&l.faction_owner>=nf)){error="invalid location data";return false;}l.specialty=uint8_t(sp);l.biome=TerrainKind(biome);l.settlement_level=uint8_t(settlement);l.settlement_progress=uint8_t(progress);for(auto&v:l.resources)if(!(in>>v)){error="truncated resources";return false;}for(auto&v:l.regen)if(!(in>>v)){error="truncated regeneration";return false;}for(auto&v:l.shortage_cooldown)if(!(in>>v)){error="truncated shortage cooldown";return false;}}
    for(auto&e:tmp.edges)if(!(in>>e.from>>e.to>>e.cost>>e.capacity>>e.hazard>>e.crossing)||e.from>=nl||e.to>=nl){error="invalid edge data";return false;}
    std::sort(tmp.edges.begin(),tmp.edges.end(),[](const Edge&a,const Edge&b){return a.from<b.from||(a.from==b.from&&a.to<b.to);});tmp.edge_offsets_.assign(nl+1,0);for(const auto&e:tmp.edges)++tmp.edge_offsets_[size_t(e.from)+1];for(size_t i=1;i<tmp.edge_offsets_.size();++i)tmp.edge_offsets_[i]+=tmp.edge_offsets_[i-1];
    for(auto&a:tmp.agents){int dx,dy;unsigned axis,hunger,belief,belief_trust,migrating,endurance,intellect,strength,agility,perception,greed,loyalty,cruelty,curiosity,trust;if(!(in>>a.location>>a.destination>>a.travel_origin>>a.x>>a.y>>a.travel_left>>a.travel_waypoint>>axis>>dx>>dy>>a.energy>>a.age>>a.zero_energy_ticks>>a.birth_cooldown>>a.wounds>>endurance>>intellect>>strength>>agility>>perception>>hunger>>belief>>belief_trust>>a.active>>migrating>>a.generation>>greed>>loyalty>>cruelty>>curiosity>>trust>>a.faction>>a.rng)||a.location>=nl||a.x>=ww||a.y>=hh||(a.destination!=invalid_id&&a.destination>=nl)||(a.faction!=invalid_id&&a.faction>=nf)||belief>3||belief_trust>100||migrating>1){error="invalid agent data";return false;}a.move_dx=int8_t(dx);a.move_dy=int8_t(dy);a.travel_axis=uint8_t(axis);a.core={uint8_t(endurance),uint8_t(intellect),uint8_t(strength),uint8_t(agility),uint8_t(perception)};a.hunger_phase=uint8_t(hunger);a.decree_belief=uint8_t(belief);a.decree_trust=uint8_t(belief_trust);a.migrating=migrating!=0;a.traits={uint8_t(greed),uint8_t(loyalty),uint8_t(cruelty),uint8_t(curiosity),uint8_t(trust)};for(auto&v:a.inventory)if(!(in>>v)){error="truncated inventory";return false;}for(auto&v:a.items)if(!(in>>v)){error="truncated items";return false;}for(auto&v:a.item_quality){unsigned q;if(!(in>>q)){error="truncated item quality";return false;}v=uint8_t(q);}for(auto&r:a.relations)if(!(in>>r.peer>>r.trust>>r.grudge>>r.affinity)){error="truncated relations";return false;}}
    std::vector<uint8_t> seen(na);for(size_t i=0;i<nactive;++i){Id id;if(!(in>>id)||id>=na||seen[id]||!tmp.agents[id].active){error="invalid active slot list";return false;}seen[id]=1;tmp.active_ids_.push_back(id);}for(size_t i=0;i<nfree;++i){Id id;if(!(in>>id)||id>=na||seen[id]||tmp.agents[id].active){error="invalid free slot list";return false;}seen[id]=1;tmp.free_slots_.push_back(id);}
    for(auto&f:tmp.factions){unsigned sp,decree;if(!(in>>f.id>>f.leader>>f.member_count>>f.stability>>f.crisis_cooldown>>f.raid_cooldown>>f.decree_cooldown>>sp>>decree>>f.active)||f.id>=nf||(f.leader!=invalid_id&&f.leader>=na)||sp>=resource_kind_count||decree>3){error="invalid faction data";return false;}f.specialty=uint8_t(sp);f.decree=uint8_t(decree);for(auto&v:f.pooled)if(!(in>>v)){error="truncated faction pool";return false;}for(auto&v:f.territory)if(!(in>>v)){error="truncated faction territory";return false;}}
    {std::string tag;if(!(in>>tag)||tag!="SCRATCH"){error="missing regional simulation state";return false;}for(size_t i=0;i<nl;++i)if(!(in>>tmp.region_residents_[i]>>tmp.region_x_sum_[i]>>tmp.region_y_sum_[i])){error="truncated regional simulation state";return false;}}
    for(size_t i=0;i<nhistory;++i){auto&r=tmp.presence_history[i];unsigned kind;if(!(in>>r.tick>>r.agent>>r.generation>>r.from>>r.to>>kind)||kind>uint8_t(PresenceKind::Change)){error="invalid presence history";return false;}r.kind=PresenceKind(kind);}
    std::vector<Event> log(nlog);for(auto&e:log){int dx,dy;if(!(in>>e.tick>>e.type>>e.actor>>e.subject>>e.value>>e.origin>>e.x>>e.y>>dx>>dy>>e.actor_generation>>e.subject_generation>>e.other_generation)){error="truncated chronicle";return false;}e.dx=int8_t(dx);e.dy=int8_t(dy);}tmp.chronicle.restore(log.data(),log.size(),dropped);
    std::string lore_tag;if(!(in>>lore_tag)||lore_tag!="LORE"){error="missing lore history";return false;}std::vector<Event> lore_events(nlore);for(auto&e:lore_events){int dx,dy;if(!(in>>e.tick>>e.type>>e.actor>>e.subject>>e.value>>e.origin>>e.x>>e.y>>dx>>dy>>e.actor_generation>>e.subject_generation>>e.other_generation)){error="truncated lore history";return false;}e.dx=int8_t(dx);e.dy=int8_t(dy);}tmp.lore.restore(lore_events.data(),lore_events.size(),lore_dropped);
    tmp.mods_=mods_;tmp.mod_enabled_=mod_enabled_;tmp.components_=components_;tmp.actions_=actions_;tmp.mod_errors_=mod_errors_;tmp.action_callbacks_=action_callbacks_;tmp.action_owners_=action_owners_;
    try{for(Mod* mod:mods_){std::string name;if(!(in>>name)||name!=mod->name()||!mod->load_state(in)){error="snapshot mod state mismatch or invalid state: "+std::string(mod->name());return false;}}}catch(const std::exception&e){error=std::string("mod restore hook failed: ")+e.what();return false;}catch(...){error="mod restore hook failed: unknown exception";return false;}
    *this=std::move(tmp);return true;
}

}
