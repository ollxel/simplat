#include "sim/engine.hpp"
#include <algorithm>
#include <climits>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>

namespace sim {
uint64_t mix64(uint64_t x) noexcept {
  x += 0x9e3779b97f4a7c15ULL; x=(x^(x>>30))*0xbf58476d1ce4e5b9ULL;
  x=(x^(x>>27))*0x94d049bb133111ebULL; return x^(x>>31);
}
EventLog::EventLog(size_t capacity):data_(capacity?new Event[capacity]:nullptr),capacity_(capacity){}
void EventLog::grow(size_t capacity){if(capacity<=capacity_)return;auto next=std::make_unique<Event[]>(capacity);for(size_t i=0;i<size_;++i)next[i]=at(i);data_=std::move(next);capacity_=capacity;begin_=0;}
void EventLog::push(Event e) noexcept {
  if(!capacity_)return;
  if(size_<capacity_){data_[(begin_+size_)%capacity_]=e;++size_;}
  else{data_[begin_]=e;begin_=(begin_+1)%capacity_;++dropped_;}
}
const Event& EventLog::at(size_t i) const noexcept{return data_[(begin_+i)%capacity_];}
void EventLog::restore(const Event* events,size_t count,uint64_t dropped) noexcept{begin_=0;size_=std::min(count,capacity_);dropped_=dropped;for(size_t i=0;i<size_;++i)data_[i]=events[i];}
World::World():chronicle(default_event_capacity){}
bool World::inside(int32_t x,int32_t y) const noexcept{return x>=0&&y>=0&&x<width&&y<height;}
bool World::cell_occupied(uint32_t index) const noexcept{
  if(index>=cells.size())return true;
  if(occupancy_ready_)return occupancy_[index]!=invalid_id;
  for(Id id=0;id<alive.size();++id)if(alive[id]&&uint32_t(pos_y[id])*width+uint32_t(pos_x[id])==index)return true;
  return false;
}
const Cell& World::cell(int32_t x,int32_t y) const noexcept{return inside(x,y)?cells[size_t(y)*width+size_t(x)]:invalid_cell_;}
Cell& World::cell(int32_t x,int32_t y) noexcept{return inside(x,y)?cells[size_t(y)*width+size_t(x)]:invalid_cell_;}

void World::initialize(uint64_t s,uint32_t count,uint16_t w,uint16_t h){
  if(!w||!h||uint64_t(w)*h>100000000ULL||count>max_agents)throw std::invalid_argument("invalid world dimensions or agent count");
  seed=s;if(weight_seed==UINT64_MAX)weight_seed=s;tick=0;width=w;height=h;cells.assign(size_t(w)*h,Cell{});chronicle.clear();energy_ledger_={};first_population_cap_tick_=UINT64_MAX;forensic_capture_=false;ecology_source_samples_.fill(0);ecology_burn_samples_.fill(0);ecology_population_samples_.fill(0);ecology_window_sources_=ecology_window_agent_ticks_=0;ecology_window_burn_=0;ecology_window_cursor_=ecology_window_count_=0;fertility_mass_=0;active_generators_=0;battery_structures_=generator_structures_=wall_structures_=0;living_agents_=count;
  constexpr uint64_t zone_x_salt=0x9e3779b97f4a7c15ULL,zone_y_salt=0xd1b54a32d192ed03ULL;
  for(uint32_t i=0;i<cells.size();++i){
    Cell& c=cells[i];const uint64_t n=mix64(seed^i);const uint32_t x=i%w,y=i/w;
    const uint64_t zone=mix64(seed^uint64_t(x/12)*zone_x_salt^uint64_t(y/12)*zone_y_salt)%100;
    c.fertility=uint8_t(zone<10?3:zone<28?1:0);
    const uint64_t terrain=mix64(seed^uint64_t(x/8)*0x9e3779b9ULL^uint64_t(y/8)*0x85ebca6bULL);
    c.terrain=(n%1000<55)?Terrain::Water:(terrain%100<18?Terrain::Bush:Terrain::Ground);
    if(n%1301==0){c.terrain=Terrain::Tree;c.obstacle_hp=160;}
    else if(n%1877==1){c.terrain=Terrain::Boulder;c.obstacle_hp=220;}
    if(c.terrain!=Terrain::Water)fertility_mass_+=c.fertility;
    if(c.terrain!=Terrain::Water){if(c.fertility==3)c.energy=225+uint32_t((n>>16)%450);else if(c.fertility==1)c.energy=50+uint32_t((n>>19)%175);else if(n%997==0)c.energy=25+uint32_t((n>>16)%125);}
  }
  const uint64_t infrastructure_headroom=(uint64_t(fertility_mass_)/std::max<uint16_t>(1,parameters.nutrient_regen_period)+uint64_t(generator_structure_limit())*parameters.generator_output_per_tick)*85/55;
  const size_t reserve_births=std::max<size_t>(64,size_t(count)/2);
  // SoA storage is deliberately larger than the current ecological limit:
  // later generator build-out and a rolling burn estimate may raise capacity.
  const size_t cap=std::min<size_t>(max_agents,std::max<size_t>({256,size_t(count)+reserve_births,size_t(std::min<uint64_t>(max_agents,infrastructure_headroom*2))}));
#define ALLOC(field,type,value) field.assign(cap,type(value))
  ALLOC(pos_x,int32_t,0);ALLOC(pos_y,int32_t,0);ALLOC(hp,int32_t,0);ALLOC(max_hp,int32_t,100);
  ALLOC(energy,int32_t,0);ALLOC(max_energy,int32_t,1000);ALLOC(strength,int32_t,10);
  ALLOC(perception_radius,uint8_t,6);ALLOC(sex,uint8_t,0);ALLOC(repro_flag,uint8_t,0);ALLOC(alive,uint8_t,0);ALLOC(clan_id,uint32_t,0);
  ALLOC(gestation_timer,uint16_t,0);ALLOC(pending_child_genome_idx,uint32_t,invalid_id);
  ALLOC(build_cooldown,uint16_t,0);ALLOC(birth_cooldown,uint16_t,0);
  birth_tick.assign(cap,UINT64_MAX);
#undef ALLOC
  intents_.resize(cap);has_intent_.assign(cap,0);occupancy_.assign(size_t(w)*h,invalid_id);occupancy_ready_=true;configured_initial_agents_=count;
  const uint32_t clan_count=(count+7u)/8u;
  const uint32_t colony_columns=clan_count?uint32_t(std::ceil(std::sqrt(double(clan_count)*double(w)/double(h)))):1u;
  const uint32_t colony_rows=clan_count?(clan_count+colony_columns-1)/colony_columns:1u;
  const uint32_t colony_spacing=std::min<uint32_t>(uint32_t(w)/std::max(1u,colony_columns),uint32_t(h)/std::max(1u,colony_rows));
  // Founder clans start as separated, resource-aware seed colonies rather than
  // unrelated individuals scattered across the map. This establishes local
  // social context; all subsequent movement, work, sharing and conflict remain
  // emergent decisions made by the agents' controllers.
  const bool seed_colonies=count&&uint64_t(count)*5<=cells.size()&&colony_spacing>=6;
  for(uint32_t id=0;id<count;++id){
    uint64_t n=mix64(seed^uint64_t(id)*0xd1b54a32d192ed03ULL);int32_t x=0,y=0;bool placed=false;
    if(seed_colonies){
      const uint32_t clan=id/8u,col=clan%colony_columns,row=clan/colony_columns;
      int32_t cx=int32_t(((2u*col+1u)*uint32_t(w))/(2u*colony_columns));
      int32_t cy=int32_t(((2u*row+1u)*uint32_t(h))/(2u*colony_rows));
      cx=std::clamp(cx,2,int32_t(w)-3);cy=std::clamp(cy,2,int32_t(h)-3);
      // Nudge the colony center toward the best nearby forage pocket without
      // allowing neighboring clan territories to overlap.
      int32_t best_x=cx,best_y=cy;int64_t best_score=INT64_MIN;
      for(int oy=-1;oy<=1;++oy)for(int ox=-1;ox<=1;++ox){const int sx=cx+ox,sy=cy+oy;int64_t score=0;
        for(int yy=std::max(0,sy-2);yy<=std::min<int32_t>(h-1,sy+2);++yy)for(int xx=std::max(0,sx-2);xx<=std::min<int32_t>(w-1,sx+2);++xx){const Cell& patch=cell(xx,yy);if(patch.terrain!=Terrain::Water)score+=int64_t(patch.fertility)*80+std::min<uint32_t>(patch.energy,1200u)/20u;}
        if(score>best_score){best_score=score;best_x=sx;best_y=sy;}
      }
      std::array<uint32_t,25> candidates{};size_t candidate_count=0;
      for(int yy=best_y-2;yy<=best_y+2;++yy)for(int xx=best_x-2;xx<=best_x+2;++xx){if(!inside(xx,yy))continue;const uint32_t ci=uint32_t(yy)*w+uint32_t(xx);if(cells[ci].terrain!=Terrain::Water&&!cells[ci].obstacle_hp&&occupancy_[ci]==invalid_id)candidates[candidate_count++]=ci;}
      if(candidate_count){const size_t start=size_t(n%candidate_count);for(size_t k=0;k<candidate_count;++k){const uint32_t ci=candidates[(start+k)%candidate_count];if(occupancy_[ci]==invalid_id){x=int32_t(ci%w);y=int32_t(ci/w);placed=true;break;}}}
    }
    if(!placed){uint32_t tries=0;
      do{n=mix64(n+tries++);x=int32_t(n%w);y=int32_t((n>>32)%h);}while((cell(x,y).terrain==Terrain::Water||occupancy_[size_t(y)*w+size_t(x)]!=invalid_id)&&tries<32);
      if(cell(x,y).terrain==Terrain::Water||occupancy_[size_t(y)*w+size_t(x)]!=invalid_id){bool found=false;const uint32_t start=uint32_t(n%cells.size());for(uint32_t k=0;k<cells.size();++k){const uint32_t ci=(start+k)%uint32_t(cells.size());if(cells[ci].terrain!=Terrain::Water&&!cells[ci].obstacle_hp&&occupancy_[ci]==invalid_id){x=int32_t(ci%w);y=int32_t(ci/w);found=true;break;}}if(!found){x=int32_t(n%w);y=int32_t((n>>32)%h);}}
    }
    pos_x[id]=x;pos_y[id]=y;max_energy[id]=3000;energy[id]=2100;hp[id]=max_hp[id];sex[id]=uint8_t(n>>9)&1;alive[id]=1;clan_id[id]=id/8+1;occupancy_[size_t(y)*w+size_t(x)]=id;
  }
  occupancy_ready_=false;
  for(int32_t value:energy)if(value>0)energy_ledger_.initial_agent_energy+=uint64_t(value);
  for(const Cell& c:cells)energy_ledger_.initial_nutrient_energy+=c.energy;
  if(living_agents_>=carrying_capacity())first_population_cap_tick_=0;
}
void World::enable_forensic_capture(uint64_t ticks){
  const uint64_t per_tick=uint64_t(alive.size())+16;
  const uint64_t requested=std::min<uint64_t>(8000000ULL,uint64_t(default_event_capacity)+ticks*per_tick);
  chronicle.grow(size_t(requested));forensic_capture_=true;
}
size_t World::living_count() const noexcept{return living_agents_;}
uint32_t World::carrying_capacity() const noexcept{
  const uint64_t fallback_sources=uint64_t(fertility_mass_)/std::max<uint16_t>(1,parameters.nutrient_regen_period);
  uint64_t sustainable=fallback_sources*85/110;
  // Use a rolling window: the cumulative average hides recent resource depletion
  // and lets an early, cheap growth phase permanently overestimate carrying capacity.
  if(ecology_window_count_==ecology_window_size_&&ecology_window_agent_ticks_&&ecology_window_burn_>0){
    const uint64_t source_scaled=(ecology_window_sources_/ecology_window_count_)*1000+(ecology_window_sources_%ecology_window_count_)*1000/ecology_window_count_;
    const uint64_t burn=uint64_t(ecology_window_burn_);
    const uint64_t cost_scaled=(burn/ecology_window_agent_ticks_)*1000+(burn%ecology_window_agent_ticks_)*1000/ecology_window_agent_ticks_;
    if(source_scaled&&cost_scaled)sustainable=(source_scaled*85)/(cost_scaled*100);
  }
  return uint32_t(std::min<uint64_t>(alive.size(),std::max<uint64_t>(configured_initial_agents_,std::max<uint64_t>(16,sustainable))));
}

void World::fill_agent_view(Id id,AgentView& v) const noexcept{
  if(id>=alive.size())return;
  v.id=id;v.tick=tick;v.x=pos_x[id];v.y=pos_y[id];v.hp=hp[id];v.max_hp=max_hp[id];v.energy=energy[id];v.max_energy=max_energy[id];v.perception_radius=perception_radius[id];v.clan_id=clan_id[id];
  v.nearest_agent=v.nearest_adjacent_agent=v.compatible_partner=v.nearest_ally=v.nearest_enemy=invalid_id;
  v.nearest_agent_distance=v.nearest_ally_distance=v.nearest_enemy_distance=UINT16_MAX;
  v.nearby_agents=v.nearby_threats=v.nearby_allies=v.nearby_enemies=0;v.nearest_energy_cell=v.nearest_battery_cell=v.nearest_generator_cell=invalid_id;v.nearest_battery_energy=v.nearest_generator_energy=0;v.nearest_battery_distance=v.nearest_generator_distance=UINT16_MAX;v.nearby_blocks=0;v.open_exits=0;v.nearby_energy=0;v.energy_gradient_x=v.energy_gradient_y=0;v.terrain=uint8_t(Terrain::Ground);v.fertility=0;
  const int radius=perception_radius[id];int best_distance=INT_MAX,north=0,east=0,south=0,west=0;bool same_clan_partner=false;
  auto consider=[&](Id other){
    if(other==invalid_id||other==id||other>=alive.size()||!alive[other])return;
    const int d=std::abs(pos_x[other]-pos_x[id])+std::abs(pos_y[other]-pos_y[id]);if(d>radius)return;
    if(d<int(v.nearest_agent_distance)||(d==int(v.nearest_agent_distance)&&other<v.nearest_agent)){v.nearest_agent=other;v.nearest_agent_distance=uint16_t(d);}
    if(d<=1&&(v.nearest_adjacent_agent==invalid_id||other<v.nearest_adjacent_agent))v.nearest_adjacent_agent=other;
    const bool ally=clan_id[other]==clan_id[id];if(v.nearby_agents<UINT16_MAX)++v.nearby_agents;
    if(ally){if(v.nearby_allies<UINT16_MAX)++v.nearby_allies;if(d<int(v.nearest_ally_distance)||(d==int(v.nearest_ally_distance)&&other<v.nearest_ally)){v.nearest_ally=other;v.nearest_ally_distance=uint16_t(d);}}
    else{if(v.nearby_enemies<UINT16_MAX)++v.nearby_enemies;if(d<int(v.nearest_enemy_distance)||(d==int(v.nearest_enemy_distance)&&other<v.nearest_enemy)){v.nearest_enemy=other;v.nearest_enemy_distance=uint16_t(d);}if(d<=1&&strength[other]>=strength[id]&&v.nearby_threats<UINT16_MAX)++v.nearby_threats;}
    if(d<=1&&sex[other]!=sex[id]){if(ally&&!same_clan_partner){v.compatible_partner=other;same_clan_partner=true;}else if(ally==same_clan_partner&&(v.compatible_partner==invalid_id||other<v.compatible_partner))v.compatible_partner=other;}
  };
  for(int y=std::max(0,pos_y[id]-radius);y<=std::min<int>(height-1,pos_y[id]+radius);++y)for(int x=std::max(0,pos_x[id]-radius);x<=std::min<int>(width-1,pos_x[id]+radius);++x){
    const uint32_t ci=uint32_t(y)*width+uint32_t(x);const Cell& c=cells[ci];const int d=std::abs(x-pos_x[id])+std::abs(y-pos_y[id]);
    if(c.energy&& (d<best_distance||(d==best_distance&&ci<v.nearest_energy_cell))){best_distance=d;v.nearest_energy_cell=ci;}
    if(c.block==BlockType::Battery&&c.block_energy&&(d<int(v.nearest_battery_distance)||(d==int(v.nearest_battery_distance)&&ci<v.nearest_battery_cell))){v.nearest_battery_cell=ci;v.nearest_battery_energy=c.block_energy;v.nearest_battery_distance=uint16_t(d);}
    if(c.block==BlockType::Generator&&c.generator_active&&c.block_energy&&(d<int(v.nearest_generator_distance)||(d==int(v.nearest_generator_distance)&&ci<v.nearest_generator_cell))){v.nearest_generator_cell=ci;v.nearest_generator_energy=c.block_energy;v.nearest_generator_distance=uint16_t(d);}
    if(c.block!=BlockType::Empty||c.obstacle_hp)if(v.nearby_blocks<UINT16_MAX)++v.nearby_blocks;
    v.nearby_energy=std::max(v.nearby_energy,c.energy);
    if(x==pos_x[id]&&y==pos_y[id]){v.terrain=uint8_t(c.terrain);v.fertility=c.fertility;}
    if(x==pos_x[id]&&y==pos_y[id]-1)north=int(c.energy);if(x==pos_x[id]+1&&y==pos_y[id])east=int(c.energy);
    if(x==pos_x[id]&&y==pos_y[id]+1)south=int(c.energy);if(x==pos_x[id]-1&&y==pos_y[id])west=int(c.energy);
    if(occupancy_ready_)consider(occupancy_[ci]);
  }
  static constexpr int8_t dx[4]={0,1,0,-1},dy[4]={-1,0,1,0};
  for(size_t d=0;d<4;++d){const int x=pos_x[id]+dx[d],y=pos_y[id]+dy[d];if(inside(x,y)){const Cell& c=cell(x,y);if(c.terrain!=Terrain::Water&&!c.obstacle_hp&&c.block!=BlockType::Wall&&!cell_occupied(uint32_t(y)*width+uint32_t(x)))++v.open_exits;}}
  v.energy_gradient_x=east-west;v.energy_gradient_y=south-north;
  if(!occupancy_ready_)for(Id other=0;other<alive.size();++other)consider(other);
}
bool World::dispatch_intent(Id id,const ActionIntent& in) noexcept{if(id>=alive.size()||!alive[id])return false;intents_[id]=in;has_intent_[id]=1;return true;}
void World::add_mod(Mod& m){
  struct Registrar final:ModRegistrar{World& w;explicit Registrar(World& world):w(world){}bool add_component(std::string_view s)override{return w.register_component(s);}bool add_action(std::string_view s,ActionCallback c)override{return w.register_action(s,std::move(c));}} registrar(*this);
  mods_.push_back(&m);m.on_register(registrar);m.on_init(*this);m.on_attach(*this,uint32_t(mods_.size()-1));
}
bool World::register_component(std::string_view s){components_.emplace_back(s);return true;}
bool World::register_action(std::string_view s,ActionCallback c){actions_.emplace_back(s);action_callbacks_.push_back(std::move(c));return true;}
void World::record(Event event) noexcept{if(!event.clan&&event.actor<clan_id.size())event.clan=clan_id[event.actor];chronicle.push(event);for(Mod* m:mods_)try{m->on_event(*this,event);}catch(...) {}}
void World::inspect_mods(Id id,std::ostream& out) const{for(Mod* m:mods_){out<<"mod "<<m->name()<<' ';m->inspect_agent(*this,id,out);out<<'\n';}}
void World::log_mods(std::ostream& out) const{for(Mod* m:mods_)m->log_summary(out);}
void World::write_web_agent_json(Id agent,std::ostream& out) const{out << '{';bool first=true;for(Mod* m:mods_){if(!first)out<<',';first=false;out<<'\"'<<m->name()<<"\":";m->write_web_agent_json(*this,agent,out);}out << '}';}
bool World::can_build_wall(uint32_t target) const noexcept{
  if(target>=cells.size()||wall_structures_>=wall_structure_limit())return false;
  const Cell& candidate=cells[target];if(candidate.block!=BlockType::Empty||candidate.terrain==Terrain::Water||candidate.obstacle_hp)return false;
  const int cx=int(target%width),cy=int(target/width);uint32_t local=0;
  for(int y=std::max(0,cy-5);y<=std::min<int>(height-1,cy+5);++y)
    for(int x=std::max(0,cx-5);x<=std::min<int>(width-1,cx+5);++x)
      local+=cells[size_t(y)*width+size_t(x)].block==BlockType::Wall;
  if(local>=6)return false;
  // A segment may shape a perimeter, but it must never seal the last escape
  // route of any living agent in its immediate neighborhood.
  static constexpr int8_t dx[4]={0,1,0,-1},dy[4]={-1,0,1,0};
  // Occupancy gives a constant-time lookup of the only four agents that can
  // be directly adjacent to this candidate; avoid a full-population scan for
  // every possible wall site considered by a builder.
  for(int side=0;side<4;++side){
    const int ax=cx+dx[side],ay=cy+dy[side];if(!inside(ax,ay))continue;
    const Id id=occupancy_[size_t(ay)*width+size_t(ax)];if(id==invalid_id||id>=alive.size()||!alive[id])continue;
    uint32_t exits=0;
    for(int d=0;d<4;++d){const int nx=pos_x[id]+dx[d],ny=pos_y[id]+dy[d];if(!inside(nx,ny))continue;const uint32_t ci=uint32_t(ny)*width+uint32_t(nx);const Cell& c=cells[ci];if(ci!=target&&c.terrain!=Terrain::Water&&!c.obstacle_hp&&c.block!=BlockType::Wall&&!cell_occupied(ci))++exits;}
    if(exits<2)return false;
  }
  return true;
}

bool World::can_build_structure(BlockType type,uint32_t target) const noexcept {
  if(target>=cells.size()||(type!=BlockType::Battery&&type!=BlockType::Generator))return false;
  const Cell& candidate=cells[target];
  if(type==BlockType::Generator&&candidate.block==BlockType::Generator&&!candidate.generator_active)return true;
  if(candidate.block!=BlockType::Empty)return false;
  if(type==BlockType::Battery&&battery_structures_>=battery_structure_limit())return false;
  if(type==BlockType::Generator&&generator_structures_>=generator_structure_limit())return false;
  const int radius=type==BlockType::Battery?6:14;
  const int x=int(target%width),y=int(target/width);
  const int min_x=std::max(0,x-radius),max_x=std::min(int(width)-1,x+radius);
  const int min_y=std::max(0,y-radius),max_y=std::min(int(height)-1,y+radius);
  for(int sy=min_y;sy<=max_y;++sy)for(int sx=min_x;sx<=max_x;++sx){
    const Cell& other=cells[size_t(sy)*width+size_t(sx)];
    if(other.block!=type)continue;
    if(std::abs(sx-x)+std::abs(sy-y)<radius)return false;
  }
  return true;
}
void World::write_web_mods_json(std::ostream& out) const{
  out << "\"mods\":{";
  for(size_t i=0;i<mods_.size();++i){if(i)out<<',';out<<'"'<<mods_[i]->name()<<"\":";mods_[i]->write_web_snapshot(*this,out);}
  out << '}';
}
void World::kill(Id id,Id killer) noexcept{
  if(!alive[id])return;if(gestation_timer[id])energy_ledger_.failed_birth_energy+=parameters.birth_energy_cost;alive[id]=0;if(living_agents_)--living_agents_;if(inside(pos_x[id],pos_y[id])){const size_t index=size_t(pos_y[id])*width+size_t(pos_x[id]);if(occupancy_[index]==id)occupancy_[index]=invalid_id;}
  Cell& c=cell(pos_x[id],pos_y[id]);const uint64_t carried=uint64_t(std::max(0,energy[id]));const uint64_t returned=carried/2;c.energy+=uint32_t(returned);energy_ledger_.death_energy_returned+=returned;energy_ledger_.death_energy_lost+=carried-returned;
  if(killer!=invalid_id)record({tick,EventType::Kill,killer,id,uint32_t(pos_y[id])*width+uint32_t(pos_x[id]),energy[id]});
  record({tick,EventType::Death,id,invalid_id,uint32_t(pos_y[id])*width+uint32_t(pos_x[id]),energy[id]});for(Mod* m:mods_)m->on_death(*this,id);
}
void World::spawn(Id parent_a,Id parent_b) noexcept{
  Id slot=invalid_id;for(Id i=configured_initial_agents_;i<alive.size();++i)if(!alive[i]){slot=i;break;}if(slot==invalid_id)for(Id i=0;i<configured_initial_agents_;++i)if(!alive[i]){slot=i;break;}if(slot==invalid_id){energy_ledger_.failed_birth_energy+=parameters.birth_energy_cost;return;}
  const uint64_t n=mix64(seed^tick^uint64_t(parent_a)*0x9e3779b97f4a7c15ULL^uint64_t(parent_b));int32_t x=-1,y=-1;
  for(uint32_t k=0;k<9;++k){const uint32_t p=(uint32_t(n%9)+k)%9;const int32_t tx=std::clamp(pos_x[parent_a]+int32_t(p%3)-1,0,int32_t(width)-1),ty=std::clamp(pos_y[parent_a]+int32_t(p/3)-1,0,int32_t(height)-1);const Cell& c=cell(tx,ty);const uint32_t ci=uint32_t(ty)*width+uint32_t(tx);if(c.terrain!=Terrain::Water&&!c.obstacle_hp&&!cell_occupied(ci)){x=tx;y=ty;break;}}
  if(x<0)for(uint32_t k=0;k<cells.size();++k){const uint32_t ci=(uint32_t(n%cells.size())+k)%uint32_t(cells.size());const Cell& c=cells[ci];if(c.terrain!=Terrain::Water&&!c.obstacle_hp&&!cell_occupied(ci)){x=int32_t(ci%width);y=int32_t(ci/width);break;}}if(x<0){energy_ledger_.failed_birth_energy+=parameters.birth_energy_cost;return;}
  pos_x[slot]=x;pos_y[slot]=y;hp[slot]=max_hp[slot]=100;max_energy[slot]=3000;energy[slot]=std::clamp<int32_t>(parameters.birth_energy_cost,1,max_energy[slot]);energy_ledger_.birth_energy_issued+=uint64_t(energy[slot]);alive[slot]=1;sex[slot]=uint8_t(n>>17)&1;++living_agents_;
  strength[slot]=std::clamp((strength[parent_a]+strength[parent_b])/2+int32_t(n%3)-1,1,100);perception_radius[slot]=perception_radius[parent_a];clan_id[slot]=clan_id[parent_a];
  gestation_timer[slot]=0;build_cooldown[slot]=0;birth_cooldown[slot]=0;pending_child_genome_idx[slot]=invalid_id;repro_flag[slot]=0;birth_tick[slot]=tick;
  for(Mod* m:mods_)m->on_birth(*this,slot,parent_a,parent_b);record({tick,EventType::Birth,slot,parent_a,uint32_t(y)*width+uint32_t(x),int32_t(parent_b)});
}
void World::tick_once() noexcept{
  const uint32_t tick_population=living_agents_;
  const uint64_t source_before=energy_ledger_.natural_regen+energy_ledger_.generator_output;
  const auto total_burn=[](const EnergyLedger& e) noexcept -> int64_t {const uint64_t reproduction=e.reproduction_cost>e.birth_energy_issued?e.reproduction_cost-e.birth_energy_issued:0;return int64_t(e.metabolism_spent+e.movement_spent+e.attack_spent+e.break_spent+e.structure_energy_dissipated+e.wall_build_spent+e.battery_build_spent+e.generator_build_spent+reproduction+e.death_energy_lost);};
  const int64_t burn_before=total_burn(energy_ledger_);
  std::fill(occupancy_.begin(),occupancy_.end(),invalid_id);for(Id id=0;id<alive.size();++id)if(alive[id]&&inside(pos_x[id],pos_y[id]))occupancy_[size_t(pos_y[id])*width+size_t(pos_x[id])]=id;occupancy_ready_=true;
  for(Id id=0;id<alive.size();++id)if(alive[id])for(Mod* m:mods_)if(m->supplies_intents()){AgentView view{};fill_agent_view(id,view);ActionIntent intent{};try{if(m->on_agent_tick(*this,id,view,intent)){intents_[id]=intent;has_intent_[id]=1;break;}}catch(...) {}}
  const uint16_t metabolism_period=std::max<uint16_t>(1,parameters.base_metabolism_period);
  for(Id id=0;id<alive.size();++id)if(alive[id]&&birth_tick[id]!=tick){
    if(build_cooldown[id])--build_cooldown[id];if(birth_cooldown[id])--birth_cooldown[id];
    const int32_t energy_before=energy[id];uint32_t adjacent_allies=0;
    for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx){if(!dx&&!dy)continue;const int x=pos_x[id]+dx,y=pos_y[id]+dy;if(!inside(x,y))continue;const Id other=occupancy_[size_t(y)*width+size_t(x)];if(other!=invalid_id&&other!=id&&clan_id[other]==clan_id[id])++adjacent_allies;}
    const uint64_t metabolic_phase=(tick+uint64_t(id))/metabolism_period;
    const bool due=((tick+uint64_t(id))%metabolism_period)==0;
    const bool cooperative_rest=adjacent_allies>=2&&(metabolic_phase%2u)==0u;
    if(due&&!cooperative_rest){const int32_t before=energy[id];energy[id]=std::max(0,energy[id]-1);const uint64_t spent=uint64_t(std::max(0,before-energy[id]));energy_ledger_.metabolism_spent+=spent;if(!has_intent_[id]||intents_[id].action==uint32_t(Action::None))energy_ledger_.idle_metabolism_spent+=spent;else energy_ledger_.active_metabolism_spent+=spent;}
    if(energy[id]<=0||hp[id]<=0){kill(id);continue;}
    const ActionIntent in=intents_[id];bool succeeded=false,custom=false;
    if(has_intent_[id]&&in.action>=0x10000u){const uint32_t index=in.action-0x10000u;if(index<action_callbacks_.size()){try{action_callbacks_[index](*this,id,in.target,in.argument);succeeded=true;}catch(...) {}}custom=true;}
    const Action action=has_intent_[id]?Action(in.action):Action::None;const uint32_t ci=uint32_t(pos_y[id])*width+uint32_t(pos_x[id]);
    auto adjacent_agent=[&](Id target){return target<alive.size()&&alive[target]&&target!=id&&std::abs(pos_x[target]-pos_x[id])<=1&&std::abs(pos_y[target]-pos_y[id])<=1;};
    if(!custom)switch(action){
      case Action::Move:{const uint32_t packed=uint32_t(in.argument);const uint8_t bx=uint8_t(packed),by=uint8_t(packed>>8);const int dx=bx<128?bx:int(bx)-256,dy=by<128?by:int(by)-256;const int nx=pos_x[id]+(dx>0?1:dx<0?-1:0),ny=pos_y[id]+(dy>0?1:dy<0?-1:0);if((dx==0)^(dy==0)){if(inside(nx,ny)&&cell(nx,ny).terrain!=Terrain::Water&&!cell(nx,ny).obstacle_hp&&cell(nx,ny).block!=BlockType::Wall&&occupancy_[size_t(ny)*width+size_t(nx)]==invalid_id){occupancy_[ci]=invalid_id;pos_x[id]=nx;pos_y[id]=ny;occupancy_[size_t(ny)*width+size_t(nx)]=id;const int32_t before=energy[id];energy[id]=std::max(0,energy[id]-1);energy_ledger_.movement_spent+=uint64_t(std::max(0,before-energy[id]));++energy_ledger_.moves;succeeded=true;}}break;}
      case Action::Harvest:if(in.target<cells.size()){Cell& c=cells[in.target];const int dx=std::abs(int(in.target%width)-pos_x[id]),dy=std::abs(int(in.target/width)-pos_y[id]);if(dx<=perception_radius[id]&&dy<=perception_radius[id]){const uint32_t n=std::min<uint32_t>({c.energy,500u,uint32_t(std::max(0,max_energy[id]-energy[id]))});if(n){const int32_t before=energy[id];c.energy-=n;energy[id]+=int32_t(n);energy_ledger_.harvested+=n;++energy_ledger_.harvest_actions;succeeded=true;if(n>=400||(before<max_energy[id]/4&&energy[id]>=max_energy[id]/4))record({tick,EventType::Harvest,id,invalid_id,in.target,int32_t(n)});}}}break;
      case Action::Attack:if(adjacent_agent(in.target)&&clan_id[in.target]!=clan_id[id]&&energy[id]>=3){
        energy[id]-=3;energy_ledger_.attack_spent+=3;++energy_ledger_.attacks;
        uint32_t cover=0,support=0;static constexpr int8_t cdx[4]={0,1,0,-1},cdy[4]={-1,0,1,0};
        for(int d=0;d<4;++d)if(cell(pos_x[in.target]+cdx[d],pos_y[in.target]+cdy[d]).block==BlockType::Wall)++cover;
        for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx){if(!dx&&!dy)continue;const int sx=pos_x[in.target]+dx,sy=pos_y[in.target]+dy;if(!inside(sx,sy))continue;const Id ally=occupancy_[size_t(sy)*width+size_t(sx)];if(ally!=invalid_id&&ally!=in.target&&clan_id[ally]==clan_id[in.target])++support;}
        // Defensive value scales with both architecture and nearby colony members:
        // walls and local allies each provide one cover tier; combined damage reduction is capped at 50%.
        const uint32_t protection=std::min<uint32_t>(2,(cover?1u:0u)+(support>=2?1u:0u));
        const int32_t base_damage=std::max(1,strength[id]/2);const int32_t damage=std::max(1,base_damage*int32_t(4-protection)/4);
        hp[in.target]-=damage;succeeded=true;record({tick,EventType::Attack,id,in.target,ci,damage});
        if(hp[in.target]<=0){const int32_t loot=std::max(0,energy[in.target])/4;energy[in.target]-=loot;energy[id]+=loot;energy_ledger_.attack_loot_transferred+=uint64_t(loot);kill(in.target,id);}
      }break;
      case Action::Share:if(adjacent_agent(in.target)&&clan_id[in.target]==clan_id[id]){const int32_t reserve=std::max(300,max_energy[id]/2);const int32_t surplus=std::max(0,energy[id]-reserve);const int32_t room=std::max(0,max_energy[in.target]-energy[in.target]);const int32_t amount=std::min({150,surplus,room});if(amount){energy[id]-=amount;energy[in.target]+=amount;energy_ledger_.shared+=uint64_t(amount);++energy_ledger_.shares;succeeded=true;record({tick,EventType::Share,id,in.target,ci,amount});}}break;
      case Action::Divide:{const int32_t cost=std::max<int32_t>(1,parameters.birth_energy_cost);if(!gestation_timer[id]&&!birth_cooldown[id]&&living_agents_<carrying_capacity()&&energy[id]>=std::max<int32_t>(1800,cost*3)){energy[id]-=cost;energy_ledger_.reproduction_cost+=uint64_t(cost);++energy_ledger_.divisions;gestation_timer[id]=80;birth_cooldown[id]=std::max<uint16_t>(80,parameters.birth_cooldown_ticks);pending_child_genome_idx[id]=id;repro_flag[id]=1;succeeded=true;}break;}
      case Action::Build:{
        if(build_cooldown[id]||in.target>=cells.size())break;Cell& c=cells[in.target];const int tx=int(in.target%width),ty=int(in.target/width);
        if(std::abs(tx-pos_x[id])+std::abs(ty-pos_y[id])!=1||c.terrain==Terrain::Water||c.obstacle_hp||cell_occupied(in.target))break;
        const BlockType type=BlockType(in.argument);const int32_t reserve=std::max(300,max_energy[id]/4);
        if(type==BlockType::Wall&&c.block==BlockType::Empty&&can_build_wall(in.target)&&energy[id]>=int32_t(parameters.wall_build_cost)+reserve){uint8_t exits=0;static constexpr int8_t dx[4]={0,1,0,-1},dy[4]={-1,0,1,0};for(size_t d=0;d<4;++d){const int x=pos_x[id]+dx[d],y=pos_y[id]+dy[d];if(inside(x,y)){const Cell& near=cell(x,y);if(near.terrain!=Terrain::Water&&!near.obstacle_hp&&near.block!=BlockType::Wall&&uint32_t(y)*width+uint32_t(x)!=in.target)++exits;}}if(exits<2)break;c.block=BlockType::Wall;c.block_hp=std::max<uint16_t>(1,parameters.wall_hp);++wall_structures_;energy[id]-=parameters.wall_build_cost;energy_ledger_.wall_build_spent+=parameters.wall_build_cost;++energy_ledger_.builds;succeeded=true;record({tick,EventType::WallBuilt,id,invalid_id,in.target,-int32_t(parameters.wall_build_cost)});}
        else if(type==BlockType::Battery&&c.block==BlockType::Empty&&can_build_structure(type,in.target)&&energy[id]>=int32_t(parameters.battery_build_cost)+reserve){c.block=BlockType::Battery;c.block_hp=160;++battery_structures_;energy[id]-=parameters.battery_build_cost;energy_ledger_.battery_build_spent+=parameters.battery_build_cost;++energy_ledger_.builds;succeeded=true;record({tick,EventType::BatteryBuilt,id,invalid_id,in.target,-int32_t(parameters.battery_build_cost)});}
        else if(type==BlockType::Generator&&can_build_structure(type,in.target)){const uint16_t contribution=std::max<uint16_t>(1,parameters.generator_contribution);const uint16_t remaining=c.generator_progress>=parameters.generator_build_cost?0:uint16_t(parameters.generator_build_cost-c.generator_progress);const uint16_t amount=std::min(contribution,remaining);if(amount&&energy[id]>=int32_t(amount)+reserve){if(c.block==BlockType::Empty){c.block=BlockType::Generator;c.block_hp=300;c.generator_progress=0;c.generator_active=0;c.block_energy=0;++generator_structures_;}c.generator_progress=uint16_t(std::min<uint32_t>(parameters.generator_build_cost,uint32_t(c.generator_progress)+amount));energy[id]-=amount;energy_ledger_.generator_build_spent+=amount;++energy_ledger_.builds;succeeded=true;record({tick,EventType::GeneratorContribution,id,invalid_id,in.target,amount});if(c.generator_progress>=parameters.generator_build_cost){c.generator_active=1;++active_generators_;record({tick,EventType::GeneratorCompleted,id,invalid_id,in.target,parameters.generator_output_per_tick});}}}
        if(succeeded)build_cooldown[id]=parameters.build_cooldown_ticks;break;
      }
      case Action::Transfer:{if(in.target>=cells.size())break;Cell& c=cells[in.target];const int tx=int(in.target%width),ty=int(in.target/width);if(std::abs(tx-pos_x[id])+std::abs(ty-pos_y[id])>1)break;const int32_t rate=std::max<uint16_t>(1,parameters.transfer_rate);if(in.argument<0&&(c.block==BlockType::Battery||(c.block==BlockType::Generator&&c.generator_active))){const uint32_t cap=std::max<uint16_t>(1,c.block==BlockType::Battery?parameters.battery_capacity:parameters.generator_capacity);const uint32_t before=c.block_energy*4/cap;const int32_t amount=std::min<int32_t>({rate,int32_t(c.block_energy),std::max(0,max_energy[id]-energy[id])});if(amount){c.block_energy-=uint32_t(amount);energy[id]+=amount;if(c.block==BlockType::Battery){energy_ledger_.battery_withdrawn+=uint64_t(amount);record({tick,EventType::EnergyFlow,id,2u,in.target,amount});}else{energy_ledger_.generator_withdrawn+=uint64_t(amount);record({tick,EventType::EnergyFlow,id,3u,in.target,amount});}++energy_ledger_.transfers;succeeded=true;if(before!=c.block_energy*4/cap)record({tick,EventType::Transfer,id,invalid_id,in.target,amount});}}else if(in.argument>0&&c.block==BlockType::Battery){const int32_t reserve=std::max(300,max_energy[id]/2);const int32_t cap=std::max<uint16_t>(1,parameters.battery_capacity);const uint32_t before=c.block_energy*4/uint32_t(cap);const int32_t amount=std::min<int32_t>({rate,std::max(0,energy[id]-reserve),std::max(0,cap-int32_t(c.block_energy))});if(amount){energy[id]-=amount;c.block_energy+=uint32_t(amount);energy_ledger_.battery_deposited+=uint64_t(amount);record({tick,EventType::EnergyFlow,id,1u,in.target,amount});++energy_ledger_.transfers;succeeded=true;if(before!=c.block_energy*4/uint32_t(cap))record({tick,EventType::GeneratorDeposit,id,invalid_id,in.target,amount});}}break;}
      case Action::Break:{if(in.target>=cells.size()||energy[id]<2)break;Cell& c=cells[in.target];const int tx=int(in.target%width),ty=int(in.target/width);if(std::abs(tx-pos_x[id])+std::abs(ty-pos_y[id])!=1)break;energy[id]-=2;energy_ledger_.break_spent+=2;++energy_ledger_.breaks;const int32_t damage=std::max(1,strength[id]*2);if(c.block!=BlockType::Empty){c.block_hp=uint16_t(c.block_hp>damage?c.block_hp-damage:0);succeeded=true;if(!c.block_hp){if(c.block==BlockType::Wall&&wall_structures_)--wall_structures_;if(c.block==BlockType::Battery){if(battery_structures_)--battery_structures_;if(c.block_energy)record({tick,EventType::BatteryBreached,id,invalid_id,in.target,int32_t(c.block_energy)});}if(c.block==BlockType::Generator){if(generator_structures_)--generator_structures_;if(c.generator_active&&active_generators_)--active_generators_;}c.energy+=c.block_energy/2;energy_ledger_.structure_energy_dissipated+=c.block_energy-c.block_energy/2;c.block=BlockType::Empty;c.block_energy=0;c.generator_progress=0;c.generator_active=0;}}else if(c.obstacle_hp){c.obstacle_hp=uint16_t(c.obstacle_hp>damage?c.obstacle_hp-damage:0);succeeded=true;}if(succeeded)record({tick,EventType::Break,id,invalid_id,in.target,damage});break;}
      default:break;
    }
    if(has_intent_[id])for(Mod* m:mods_)try{m->on_action_result(*this,id,in.action,succeeded);}catch(...) {}
    if(gestation_timer[id]&&--gestation_timer[id]==0){const Id parent=pending_child_genome_idx[id];pending_child_genome_idx[id]=invalid_id;repro_flag[id]=0;spawn(id,parent<alive.size()?parent:id);}
    if(has_intent_[id]){
      const uint32_t raw_action=in.action;const uint32_t action=raw_action<=uint32_t(Action::Break)?raw_action:0u;
      if(action<energy_ledger_.action_counts.size())++energy_ledger_.action_counts[action];
      if(succeeded)++energy_ledger_.successful_actions;else ++energy_ledger_.failed_actions;
      if(action==uint32_t(Action::None))++energy_ledger_.idle_actions;
      if(forensic_capture_){const uint32_t packed=action|(succeeded?0x80000000u:0u);const uint32_t at=uint32_t(pos_y[id])*width+uint32_t(pos_x[id]);record({tick,EventType::AgentAction,id,packed,at,energy[id]-energy_before});}
    }    if(energy_before/1000!=energy[id]/1000)record({tick,EventType::EnergyMilestone,id,invalid_id,uint32_t(pos_y[id])*width+uint32_t(pos_x[id]),energy[id]});
  }
  for(uint32_t i=0;i<cells.size();++i){Cell& c=cells[i];if(c.fertility&&c.terrain!=Terrain::Water&&c.block!=BlockType::Wall&&c.energy<5000&&(tick+i)%std::max<uint16_t>(1,parameters.nutrient_regen_period)==0){const uint32_t before=c.energy;c.energy=std::min<uint32_t>(5000,c.energy+c.fertility);energy_ledger_.natural_regen+=c.energy-before;}if(c.block==BlockType::Generator&&c.generator_active&&c.block_energy<parameters.generator_capacity){const uint32_t before=c.block_energy;c.block_energy=std::min<uint32_t>(parameters.generator_capacity,c.block_energy+parameters.generator_output_per_tick);energy_ledger_.generator_output+=c.block_energy-before;}}
  for(Mod* m:mods_)try{m->on_tick(*this,tick);}catch(...) {}
  if(first_population_cap_tick_==UINT64_MAX&&living_agents_>=carrying_capacity())first_population_cap_tick_=tick;
  energy_ledger_.agent_ticks+=tick_population;++energy_ledger_.observed_ticks;
  const uint64_t source_after=energy_ledger_.natural_regen+energy_ledger_.generator_output;
  const uint64_t source_delta=source_after>=source_before?source_after-source_before:0;
  const int64_t burn_delta=total_burn(energy_ledger_)-burn_before;
  const size_t window_slot=ecology_window_cursor_;
  if(ecology_window_count_==ecology_window_size_){ecology_window_sources_-=ecology_source_samples_[window_slot];ecology_window_burn_-=ecology_burn_samples_[window_slot];ecology_window_agent_ticks_-=ecology_population_samples_[window_slot];}
  else ++ecology_window_count_;
  ecology_source_samples_[window_slot]=source_delta;ecology_burn_samples_[window_slot]=burn_delta;ecology_population_samples_[window_slot]=tick_population;
  ecology_window_sources_+=source_delta;ecology_window_burn_+=burn_delta;ecology_window_agent_ticks_+=tick_population;
  ecology_window_cursor_=uint16_t((window_slot+1)%ecology_window_size_);
  std::fill(has_intent_.begin(),has_intent_.end(),0);++tick;
}
void World::step(uint32_t count){while(count--)tick_once();}
size_t World::events_since(uint64_t since,Event* out,size_t cap) const noexcept{size_t n=0;for(size_t i=0;i<chronicle.size()&&n<cap;++i)if(chronicle.at(i).tick>=since)out[n++]=chronicle.at(i);return n;}
uint64_t World::state_hash() const noexcept{
  uint64_t h=mix64(seed^weight_seed^tick^uint64_t(width)<<32^height^uint64_t(configured_initial_agents_));
  h=mix64(h^parameters.nutrient_regen_period^uint64_t(parameters.base_metabolism_period)<<16^uint64_t(parameters.birth_energy_cost)<<32);
  h=mix64(h^parameters.wall_build_cost^uint64_t(parameters.battery_build_cost)<<8^uint64_t(parameters.generator_build_cost)<<24^uint64_t(parameters.generator_output_per_tick)<<40);
  h=mix64(h^parameters.generator_contribution^uint64_t(parameters.build_cooldown_ticks)<<16^uint64_t(parameters.birth_cooldown_ticks)<<32^uint64_t(parameters.transfer_rate)<<48);
  h=mix64(h^parameters.battery_capacity^uint64_t(parameters.generator_capacity)<<16^uint64_t(parameters.wall_hp)<<32^uint64_t(parameters.gestation_ticks)<<48);
  const uint64_t ledger_values[]={energy_ledger_.initial_agent_energy,energy_ledger_.initial_nutrient_energy,energy_ledger_.agent_ticks,energy_ledger_.observed_ticks,energy_ledger_.natural_regen,energy_ledger_.generator_output,energy_ledger_.metabolism_spent,energy_ledger_.idle_metabolism_spent,energy_ledger_.active_metabolism_spent,energy_ledger_.movement_spent,energy_ledger_.attack_spent,energy_ledger_.attack_loot_transferred,energy_ledger_.break_spent,energy_ledger_.structure_energy_dissipated,energy_ledger_.wall_build_spent,energy_ledger_.battery_build_spent,energy_ledger_.generator_build_spent,energy_ledger_.reproduction_cost,energy_ledger_.birth_energy_issued,energy_ledger_.failed_birth_energy,energy_ledger_.death_energy_returned,energy_ledger_.death_energy_lost,energy_ledger_.harvested,energy_ledger_.shared,energy_ledger_.battery_deposited,energy_ledger_.battery_withdrawn,energy_ledger_.generator_withdrawn,energy_ledger_.moves,energy_ledger_.harvest_actions,energy_ledger_.attacks,energy_ledger_.shares,energy_ledger_.divisions,energy_ledger_.builds,energy_ledger_.transfers,energy_ledger_.breaks,energy_ledger_.successful_actions,energy_ledger_.failed_actions,energy_ledger_.idle_actions,first_population_cap_tick_};
  for(uint64_t value:ledger_values)h=mix64(h^value);
  for(uint64_t value:energy_ledger_.action_counts)h=mix64(h^value);h=mix64(h^uint64_t(forensic_capture_));
  h=mix64(h^ecology_window_sources_^ecology_window_agent_ticks_^uint64_t(ecology_window_burn_)^uint64_t(ecology_window_cursor_)<<16^uint64_t(ecology_window_count_)<<32);
  for(size_t i=0;i<ecology_window_size_;++i)h=mix64(h^ecology_source_samples_[i]^uint64_t(ecology_burn_samples_[i])<<1^uint64_t(ecology_population_samples_[i])<<32);
  for(uint32_t i=0;i<cells.size();++i){const Cell& c=cells[i];h=mix64(h^uint64_t(c.terrain)^uint64_t(c.obstacle_hp)<<8^uint64_t(c.energy)<<24^uint64_t(c.fertility)<<56^uint64_t(c.block)<<4^uint64_t(c.block_hp)<<12^uint64_t(c.generator_progress)<<28^uint64_t(c.generator_active)<<60^uint64_t(c.block_energy)<<32);}
  for(Id i=0;i<alive.size();++i)h=mix64(h^i^uint64_t(clan_id[i])<<3^uint64_t(alive[i])<<63^(alive[i]?uint64_t(uint32_t(pos_x[i]))<<8^uint64_t(uint32_t(pos_y[i]))<<24^uint64_t(uint32_t(hp[i]))<<40^uint64_t(uint32_t(max_hp[i]))<<7^uint64_t(uint32_t(energy[i]))^uint64_t(uint32_t(max_energy[i]))<<11^uint64_t(uint32_t(strength[i]))<<29^uint64_t(perception_radius[i])<<36^uint64_t(sex[i])<<44^uint64_t(repro_flag[i])<<45^uint64_t(gestation_timer[i])<<48^pending_child_genome_idx[i]^birth_tick[i]^uint64_t(build_cooldown[i])<<12^uint64_t(birth_cooldown[i])<<28:0));
  h=mix64(h^chronicle.dropped());for(size_t i=0;i<chronicle.size();++i){const Event& e=chronicle.at(i);h=mix64(h^e.tick^uint64_t(e.type)<<48^uint64_t(e.actor)<<16^e.subject^uint64_t(e.cell)<<24^uint32_t(e.value)^uint64_t(e.clan)<<32);}
  for(Mod* m:mods_){for(char ch:m->name())h=mix64(h^uint8_t(ch));h=mix64(h^m->state_hash());}return h;
}
bool World::save(const std::filesystem::path& path,std::string& error) const{
  std::ofstream f(path,std::ios::binary);if(!f){error="cannot open snapshot";return false;}f.imbue(std::locale::classic());
  f<<"SIMPLAT2D 9\n"<<seed<<' '<<tick<<' '<<width<<' '<<height<<' '<<cells.size()<<' '<<alive.size()<<' '<<configured_initial_agents_<<'\n';
  f<<parameters.nutrient_regen_period<<' '<<parameters.base_metabolism_period<<' '<<parameters.birth_energy_cost<<' '<<parameters.wall_build_cost<<' '<<parameters.battery_build_cost<<' '<<parameters.generator_build_cost<<' '<<parameters.generator_output_per_tick<<' '<<parameters.generator_contribution<<' '<<parameters.build_cooldown_ticks<<' '<<parameters.birth_cooldown_ticks<<' '<<parameters.transfer_rate<<' '<<parameters.battery_capacity<<' '<<parameters.generator_capacity<<' '<<parameters.wall_hp<<' '<<parameters.gestation_ticks<<' '<<weight_seed<<'\n';
  f<<energy_ledger_.initial_agent_energy<<' '<<energy_ledger_.initial_nutrient_energy<<' '<<energy_ledger_.agent_ticks<<' '<<energy_ledger_.observed_ticks<<' '<<energy_ledger_.natural_regen<<' '<<energy_ledger_.generator_output<<' '<<energy_ledger_.metabolism_spent<<' '<<energy_ledger_.idle_metabolism_spent<<' '<<energy_ledger_.active_metabolism_spent<<' '<<energy_ledger_.movement_spent<<' '<<energy_ledger_.attack_spent<<' '<<energy_ledger_.attack_loot_transferred<<' '<<energy_ledger_.break_spent<<' '<<energy_ledger_.structure_energy_dissipated<<' '<<energy_ledger_.wall_build_spent<<' '<<energy_ledger_.battery_build_spent<<' '<<energy_ledger_.generator_build_spent<<' '<<energy_ledger_.reproduction_cost<<' '<<energy_ledger_.birth_energy_issued<<' '<<energy_ledger_.failed_birth_energy<<' '<<energy_ledger_.death_energy_returned<<' '<<energy_ledger_.death_energy_lost<<' '<<energy_ledger_.harvested<<' '<<energy_ledger_.shared<<' '<<energy_ledger_.battery_deposited<<' '<<energy_ledger_.battery_withdrawn<<' '<<energy_ledger_.generator_withdrawn<<' '<<energy_ledger_.moves<<' '<<energy_ledger_.harvest_actions<<' '<<energy_ledger_.attacks<<' '<<energy_ledger_.shares<<' '<<energy_ledger_.divisions<<' '<<energy_ledger_.builds<<' '<<energy_ledger_.transfers<<' '<<energy_ledger_.breaks<<' '<<energy_ledger_.successful_actions<<' '<<energy_ledger_.failed_actions<<' '<<energy_ledger_.idle_actions<<' '<<first_population_cap_tick_<<' '<<forensic_capture_;for(uint64_t value:energy_ledger_.action_counts)f<<' '<<value;f<<'\n';
  f<<ecology_window_sources_<<' '<<ecology_window_burn_<<' '<<ecology_window_agent_ticks_<<' '<<ecology_window_cursor_<<' '<<ecology_window_count_<<'\n';
  for(size_t i=0;i<ecology_window_size_;++i)f<<ecology_source_samples_[i]<<' '<<ecology_burn_samples_[i]<<' '<<ecology_population_samples_[i]<<'\n';
  for(const Cell& c:cells)f<<unsigned(c.terrain)<<' '<<c.obstacle_hp<<' '<<c.energy<<' '<<unsigned(c.fertility)<<' '<<unsigned(c.block)<<' '<<c.block_hp<<' '<<c.generator_progress<<' '<<unsigned(c.generator_active)<<' '<<c.block_energy<<'\n';
  for(Id i=0;i<alive.size();++i)f<<unsigned(alive[i])<<' '<<pos_x[i]<<' '<<pos_y[i]<<' '<<hp[i]<<' '<<max_hp[i]<<' '<<energy[i]<<' '<<max_energy[i]<<' '<<strength[i]<<' '<<unsigned(perception_radius[i])<<' '<<unsigned(sex[i])<<' '<<unsigned(repro_flag[i])<<' '<<gestation_timer[i]<<' '<<pending_child_genome_idx[i]<<' '<<birth_tick[i]<<' '<<build_cooldown[i]<<' '<<birth_cooldown[i]<<' '<<clan_id[i]<<'\n';
  f<<chronicle.size()<<' '<<chronicle.dropped()<<'\n';for(size_t i=0;i<chronicle.size();++i){const Event& ev=chronicle.at(i);f<<ev.tick<<' '<<unsigned(ev.type)<<' '<<ev.actor<<' '<<ev.subject<<' '<<ev.cell<<' '<<ev.value<<' '<<ev.clan<<'\n';}
  f<<"MODS "<<mods_.size()<<'\n';for(Mod* m:mods_){std::ostringstream state;state.imbue(std::locale::classic());m->save_state(state);const std::string bytes=state.str();f<<std::quoted(std::string(m->name()))<<' '<<bytes.size()<<'\n';f.write(bytes.data(),std::streamsize(bytes.size()));f<<'\n';}
  if(!f){error="snapshot write failed";return false;}return true;
}
bool World::load(const std::filesystem::path& path,std::string& error){
  std::ifstream f(path,std::ios::binary);f.imbue(std::locale::classic());std::string magic;unsigned version;uint64_t ncell,nagent;uint32_t initial;uint64_t s,t;uint16_t w,h;bool legacy_self_split=false;
  if(!(f>>magic>>version)||magic!="SIMPLAT2D"||(version<1||version>9)||!(f>>s>>t>>w>>h>>ncell>>nagent>>initial)||(version<5&&!(f>>legacy_self_split))||nagent>max_agents||initial>nagent||ncell!=uint64_t(w)*h){error="invalid snapshot";return false;}
  try{initialize(s,initial,w,h);}catch(...){error="invalid snapshot dimensions";return false;}tick=t;
  parameters=SimulationParameters{};
  if(nagent!=alive.size()){error="agent capacity mismatch";return false;}
  if(version>=6){if(!(f>>parameters.nutrient_regen_period>>parameters.base_metabolism_period>>parameters.birth_energy_cost>>parameters.wall_build_cost>>parameters.battery_build_cost>>parameters.generator_build_cost>>parameters.generator_output_per_tick>>parameters.generator_contribution>>parameters.build_cooldown_ticks>>parameters.birth_cooldown_ticks>>parameters.transfer_rate>>parameters.battery_capacity>>parameters.generator_capacity>>parameters.wall_hp>>parameters.gestation_ticks>>weight_seed)||!parameters.nutrient_regen_period||!parameters.base_metabolism_period){error="invalid simulation parameters";return false;}}
  else if(version==5){parameters=SimulationParameters{};if(!(f>>parameters.nutrient_regen_period>>parameters.base_metabolism_period>>parameters.birth_energy_cost>>weight_seed)||!parameters.nutrient_regen_period||!parameters.base_metabolism_period){error="invalid simulation parameters";return false;}}
  else if(version>=2){uint32_t old_build,old_output,old_regen;if(!(f>>old_build>>old_output>>old_regen>>parameters.base_metabolism_period>>parameters.birth_energy_cost>>weight_seed)||!parameters.base_metabolism_period){error="invalid legacy simulation parameters";return false;}}
  else{parameters=SimulationParameters{};weight_seed=s;}
  energy_ledger_={};first_population_cap_tick_=UINT64_MAX;forensic_capture_=false;
  if(version>=7){unsigned capture=0;if(!(f>>energy_ledger_.initial_agent_energy>>energy_ledger_.initial_nutrient_energy>>energy_ledger_.agent_ticks>>energy_ledger_.observed_ticks>>energy_ledger_.natural_regen>>energy_ledger_.generator_output>>energy_ledger_.metabolism_spent>>energy_ledger_.idle_metabolism_spent>>energy_ledger_.active_metabolism_spent>>energy_ledger_.movement_spent>>energy_ledger_.attack_spent>>energy_ledger_.attack_loot_transferred>>energy_ledger_.break_spent>>energy_ledger_.structure_energy_dissipated>>energy_ledger_.wall_build_spent>>energy_ledger_.battery_build_spent>>energy_ledger_.generator_build_spent>>energy_ledger_.reproduction_cost>>energy_ledger_.birth_energy_issued>>energy_ledger_.failed_birth_energy>>energy_ledger_.death_energy_returned>>energy_ledger_.death_energy_lost>>energy_ledger_.harvested>>energy_ledger_.shared>>energy_ledger_.battery_deposited>>energy_ledger_.battery_withdrawn>>energy_ledger_.generator_withdrawn>>energy_ledger_.moves>>energy_ledger_.harvest_actions>>energy_ledger_.attacks>>energy_ledger_.shares>>energy_ledger_.divisions>>energy_ledger_.builds>>energy_ledger_.transfers>>energy_ledger_.breaks>>energy_ledger_.successful_actions>>energy_ledger_.failed_actions>>energy_ledger_.idle_actions>>first_population_cap_tick_>>capture)){error="truncated energy ledger";return false;}for(uint64_t& value:energy_ledger_.action_counts)if(!(f>>value)){error="truncated action ledger";return false;}if(capture>1){error="invalid forensic capture flag";return false;}forensic_capture_=capture!=0;}
  ecology_source_samples_.fill(0);ecology_burn_samples_.fill(0);ecology_population_samples_.fill(0);ecology_window_sources_=ecology_window_agent_ticks_=0;ecology_window_burn_=0;ecology_window_cursor_=ecology_window_count_=0;
  if(version>=8){if(!(f>>ecology_window_sources_>>ecology_window_burn_>>ecology_window_agent_ticks_>>ecology_window_cursor_>>ecology_window_count_)||ecology_window_cursor_>=ecology_window_size_||ecology_window_count_>ecology_window_size_){error="invalid ecology window";return false;}uint64_t source_sum=0,agent_sum=0;int64_t burn_sum=0;for(size_t i=0;i<ecology_window_size_;++i){if(!(f>>ecology_source_samples_[i]>>ecology_burn_samples_[i]>>ecology_population_samples_[i])){error="truncated ecology window";return false;}if(i<ecology_window_count_){source_sum+=ecology_source_samples_[i];burn_sum+=ecology_burn_samples_[i];agent_sum+=ecology_population_samples_[i];}}if(source_sum!=ecology_window_sources_||burn_sum!=ecology_window_burn_||agent_sum!=ecology_window_agent_ticks_){error="ecology window sum mismatch";return false;}}
  for(Cell& c:cells){unsigned tr;
    if(version>=6){unsigned fertility,block,active;if(!(f>>tr>>c.obstacle_hp>>c.energy>>fertility>>block>>c.block_hp>>c.generator_progress>>active>>c.block_energy)||tr>uint8_t(Terrain::Water)||fertility>UINT8_MAX||block>uint8_t(BlockType::Generator)||active>1){error="truncated or invalid cells";return false;}c.terrain=Terrain(tr);c.fertility=uint8_t(fertility);c.block=BlockType(block);c.generator_active=uint8_t(active);}
    else if(version==5){unsigned fertility;if(!(f>>tr>>c.obstacle_hp>>c.energy>>fertility)||tr>uint8_t(Terrain::Water)||fertility>UINT8_MAX){error="truncated or invalid cells";return false;}c.terrain=Terrain(tr);c.fertility=uint8_t(fertility);}
    else{unsigned block,active;uint16_t block_hp;uint32_t battery,generator_progress;if(!(f>>tr>>block>>c.obstacle_hp>>block_hp>>c.energy>>battery>>generator_progress)||tr>uint8_t(Terrain::Water)||block>uint8_t(BlockType::Generator)){error="truncated legacy cells";return false;}uint32_t build_progress=0;if(version>=2){uint64_t last_tick;if(!(f>>build_progress>>last_tick>>active)){error="truncated legacy cells";return false;}}else if(!(f>>active)){error="truncated legacy cells";return false;}c.terrain=Terrain(tr);c.fertility=c.energy?1:0;c.block=BlockType(block);c.block_hp=block_hp;c.block_energy=battery;c.generator_progress=uint16_t(std::min<uint32_t>(UINT16_MAX,generator_progress+build_progress));c.generator_active=uint8_t(active!=0);}}
  for(Id i=0;i<alive.size();++i){unsigned a,pr,sx,rf;if(!(f>>a>>pos_x[i]>>pos_y[i]>>hp[i]>>max_hp[i]>>energy[i]>>max_energy[i]>>strength[i]>>pr>>sx>>rf>>gestation_timer[i]>>pending_child_genome_idx[i]>>birth_tick[i])){error="truncated agents";return false;}if(version>=6){if(!(f>>build_cooldown[i]>>birth_cooldown[i]>>clan_id[i])){error="truncated agent state";return false;}}else if(version>=5){if(!(f>>clan_id[i])){error="truncated agent clan";return false;}}else{if(version>=3){uint64_t cooldown;if(!(f>>cooldown)){error="truncated legacy agent";return false;}build_cooldown[i]=uint16_t(cooldown>tick?std::min<uint64_t>(UINT16_MAX,cooldown-tick):0);}if(version>=4){if(!(f>>clan_id[i])){error="truncated legacy clan";return false;}}else clan_id[i]=i/8+1;}alive[i]=uint8_t(a);perception_radius[i]=uint8_t(pr);sex[i]=uint8_t(sx);repro_flag[i]=uint8_t(rf);}
  size_t count;uint64_t dropped;if(!(f>>count>>dropped)||count>8000000){error="invalid event log";return false;}std::vector<Event> events(count);
  for(Event& ev:events){unsigned type;if(!(f>>ev.tick>>type>>ev.actor>>ev.subject>>ev.cell>>ev.value)||(version>=9&&!(f>>ev.clan))||type>uint16_t(EventType::EnergyFlow)){error="truncated events";return false;}ev.type=EventType(type);}chronicle.grow(std::max<size_t>(default_event_capacity,events.size()));chronicle.restore(events.data(),events.size(),dropped);
  std::string marker;size_t mod_count;if(!(f>>marker>>mod_count)||marker!="MODS"||mod_count!=mods_.size()){error="snapshot mod order mismatch";return false;}f.ignore(std::numeric_limits<std::streamsize>::max(),'\n');
  for(size_t i=0;i<mod_count;++i){std::string name;size_t bytes;if(!(f>>std::quoted(name)>>bytes)||name!=mods_[i]->name()||bytes>64*1024*1024){error="invalid snapshot mod state";return false;}f.get();std::string state(bytes,'\0');if(bytes&&!f.read(state.data(),std::streamsize(bytes))){error="truncated mod state";return false;}f.get();std::istringstream input(state);input.imbue(std::locale::classic());if(!mods_[i]->load_state(input)){error="mod rejected snapshot state";return false;}}
  if(version<7){energy_ledger_={};for(int32_t value:energy)if(value>0)energy_ledger_.initial_agent_energy+=uint64_t(value);for(const Cell& c:cells)energy_ledger_.initial_nutrient_energy+=c.energy;first_population_cap_tick_=UINT64_MAX;forensic_capture_=false;}
  fertility_mass_=0;active_generators_=0;battery_structures_=generator_structures_=wall_structures_=0;living_agents_=0;for(const Cell& c:cells){if(c.terrain!=Terrain::Water)fertility_mass_+=c.fertility;if(c.block==BlockType::Wall)++wall_structures_;else if(c.block==BlockType::Battery)++battery_structures_;else if(c.block==BlockType::Generator){++generator_structures_;if(c.generator_active)++active_generators_;}}for(uint8_t is_alive:alive)living_agents_+=is_alive!=0;
  return true;
}
} // namespace sim
