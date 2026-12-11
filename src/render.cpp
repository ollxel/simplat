#include "sim/render.hpp"
#include "sim/settlement.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <climits>
#include <numeric>
#include <cstdlib>
#include <ostream>

namespace sim {
// ---------------------------------------------------------------------------
// Shared cell palette (F3)
// ---------------------------------------------------------------------------
// One table per palette slot. The ASCII side must keep emitting exactly the SGR
// sequences F2 emitted for each glyph; the glyph->slot table below is what the
// pre-F3 `ansi(char)` switch did, just expressed as data so the SFML glyph
// renderer can reuse the same slots for its RGB palette.
namespace {
constexpr std::array<std::string_view, glyph_color_count> ansi_table = {
    "\033[90m",   // Ground   '.'
    "\033[37m",   // Stone    '^'
    "\033[34m",   // Water    '~' '='
    "\033[33m",   // Resource '*'
    "\033[32m",   // Forest   'T'
    "\033[90m",   // Road     ':'
    "\033[1;90m", // Wall     '#'
    "\033[1;37m", // Agent    '@'
    "\033[1;33m", // Hearth   'o' '+'
    "\033[1;35m", // Hall     'O' 'H'
    "\033[35m",   // Dwelling 'h'
    "\033[92m",   // Herbs    ';'
};
const char* trait_name(size_t i) { constexpr std::array<const char*,5> n={"greed","loyalty","cruelty","curiosity","trust"}; return n[i]; }
uint8_t trait_value(const Traits& t,size_t i) { constexpr std::array<uint8_t Traits::*,5> m={&Traits::greed,&Traits::loyalty,&Traits::cruelty,&Traits::curiosity,&Traits::trust}; return t.*m[i]; }
const char* color(const char* c) { return std::getenv("NO_COLOR")?"":c; }
std::string person(uint64_t seed,Id id,uint32_t gen) { return agent_name(seed,id,gen?gen:1); }
std::string person(const World& w,Id id,uint32_t gen) { return id<w.agents.size()?person(w.seed,id,gen?gen:w.agents[id].generation):"an unknown agent"; }
std::string place(const World& w,Id id) { return id<w.locations.size()?location_name(w.seed,id):"an unknown region"; }
std::string faction(const World& w,Id id) { return id<w.factions.size()?faction_name(w.seed,id):"a faction"; }
const char* short_goal_name(uint8_t goal) {
    switch(ShortGoal(goal)) {
        case ShortGoal::SeekClay:return "seek clay";
        case ShortGoal::SeekKiln:return "seek a kiln";
        case ShortGoal::SeekStone:return "seek stone";
        case ShortGoal::Build:return "build";
        case ShortGoal::Preach:return "preach";
        default:return "none";
    }
}
void replace_slot(std::string& text,std::string_view slot,const std::string& value) {
    for(size_t at=text.find(slot);at!=std::string::npos;at=text.find(slot,at+value.size()))
        text.replace(at,slot.size(),value);
}
std::string dialogue_text(const World& w,const DialogueFragment& fragment,size_t variant,
                          Id speaker_id,Id listener_id) {
    if(fragment.templates.empty())return "shares a few quiet words";
    if(speaker_id>=w.agents.size()||listener_id>=w.agents.size())return fragment.templates.front();
    const Agent& speaker=w.agents[speaker_id];
    std::string text=fragment.templates[variant%fragment.templates.size()];
    const Faith* faith=speaker.faith!=255?w.faith(FaithId(speaker.faith)):nullptr;
    replace_slot(text,"{name}",agent_name(w.seed,speaker_id,speaker.generation));
    replace_slot(text,"{other}",agent_name(w.seed,listener_id,w.agents[listener_id].generation));
    replace_slot(text,"{faith}",faith?faith->name:"no faith");
    replace_slot(text,"{deity}",faith?faith->object:"nothing in particular");
    replace_slot(text,"{location}",location_name(w.seed,speaker.location));
    replace_slot(text,"{topic}",fragment.category);
    return text;
}
}

GlyphSpec macro_glyph(TerrainKind kind) noexcept {
    const char glyph=terrain_glyph(kind);
    return {glyph,glyph_color(glyph)};
}
GlyphSpec micro_glyph(const MicroCell& cell) noexcept {
    // Parity with the ASCII micro map: a placed stack shows its count digit,
    // an empty cell shows its terrain glyph.
    if(cell.block_count)return {char('0'+std::min<int>(9,int(cell.block_count))),GlyphColor::Stone};
    const char glyph=micro_terrain_glyph(micro_terrain(cell));
    return {glyph,glyph_color(glyph)};
}
GlyphColor glyph_color(char glyph) noexcept {
    switch(glyph) {
        case '@':return GlyphColor::Agent;
        case '~':case '=':return GlyphColor::Water;
        case 'T':return GlyphColor::Forest;
        case '^':return GlyphColor::Stone;
        case '*':return GlyphColor::Resource;
        case ';':return GlyphColor::Herbs;
        case '#':return GlyphColor::Wall;
        case 'O':case 'H':return GlyphColor::Hall;
        case 'h':return GlyphColor::Dwelling;
        case 'o':case '+':return GlyphColor::Hearth;
        case ':':return GlyphColor::Road;
        default:return GlyphColor::Ground;
    }
}
std::string_view glyph_color_ansi(GlyphColor color) noexcept {
    const size_t index=size_t(color);
    return index<ansi_table.size()?ansi_table[index]:std::string_view{};
}
char32_t settlement_micro_glyph(char layout_glyph) noexcept {
    switch(layout_glyph) {
        case '#':return U'\u2588';                 // wall -> solid block
        case 'o':case 'O':case 'h':case 'H':return U'D'; // hearth/hall/dwelling
        case ':':return U'\u00B7';                 // street -> middle dot
        case '+':return U'+';                      // gate
        default:return U'?';
    }
}
char32_t settlement_marker_glyph(uint8_t settlement_tier) noexcept {
    return settlement_tier>=3?U'\u25C6':U'\u25C7';
}
static void render_macro_map(const World& w,std::ostream& out) {
    // Colour comes from the shared palette slot of the drawn glyph (see
    // glyph_color): Ground and Road share the same SGR, exactly as the pre-F3
    // per-glyph switch did, so the emitted byte stream is unchanged.
    auto ansi=[](char c)->std::string_view{return glyph_color_ansi(glyph_color(c));};
    out<<color("\033[1;36m")<<"WORLD "<<w.width<<'x'<<w.height<<" | . plains T forest ^ mountain ~ river = ford * ore ; herbs | o hearth O hall h/H dwelling : street # wall + gate @ agent"<<color("\033[0m")<<'\n';
    std::vector<char> cells(size_t(w.width)*w.height);for(uint16_t y=0;y<w.height;++y)for(uint16_t x=0;x<w.width;++x)cells[size_t(y)*w.width+x]=macro_glyph(w.terrain_at(x,y)).glyph;
    auto on_land=[&](int x,int y){if(x<0||y<0||x>=w.width||y>=w.height)return false;const TerrainKind t=w.terrain_at(uint16_t(x),uint16_t(y));return t!=TerrainKind::River&&t!=TerrainKind::Ford&&t!=TerrainKind::Mountain;};
    auto path_put=[&](int x,int y){if(on_land(x,y))cells[size_t(y)*w.width+size_t(x)]=':';};
    auto walk_road=[&](int x0,int y0,int x1,int y1){int dx=std::abs(x1-x0),dy=std::abs(y1-y0);int sx=x0<x1?1:-1,sy=y0<y1?1:-1,err=dx-dy;for(;;){path_put(x0,y0);if(x0==x1&&y0==y1)break;int e2=2*err;if(e2>-dy){err-=dy;x0+=sx;}if(e2<dx){err+=dx;y0+=sy;}}};
    // Deterministic nearest-neighbor road network between settlements, drawn
    // before agents so the built footprint stays on top.
    {
        std::array<RoadSegment,64> roads{};
        const size_t nr=settlement_roads(w,roads.data(),roads.size());
        for(size_t k=0;k<nr;++k)walk_road(roads[k].x1,roads[k].y1,roads[k].x2,roads[k].y2);
    }
    // Agents first; settlements are stamped afterwards so homes and walls never disappear under a crowd.
    for(Id id:w.active_agent_ids()){const Agent& a=w.agents[id];if(a.x<w.width&&a.y<w.height)cells[size_t(a.y)*w.width+size_t(a.x)]='@';}
    // Deliberately 128: the macro ASCII map's bytes are a frozen contract, so this
    // buffer keeps its historical capacity even though a tier-3 city would need
    // settlement_max_cells. The SFML view uses the full size (see src/view.cpp).
    std::array<SettlementCell,128> layout{};
    for(Id sid=0;sid<w.locations.size();++sid){const size_t n=settlement_layout(w,sid,layout.data(),layout.size());for(size_t k=0;k<n;++k){const int x=int(w.locations[sid].settlement_x)+layout[k].dx,y=int(w.locations[sid].settlement_y)+layout[k].dy;if(x>=0&&y>=0&&x<w.width&&y<w.height)cells[size_t(y)*w.width+size_t(x)]=layout[k].glyph;}}
    const bool no_color=std::getenv("NO_COLOR")!=nullptr;for(uint16_t y=0;y<w.height;++y){std::string_view previous{};for(uint16_t x=0;x<w.width;++x){const char g=cells[size_t(y)*w.width+x];const std::string_view c=no_color?std::string_view{}:ansi(g);if(c.data()!=previous.data()){if(!previous.empty())out<<"\033[0m";if(!c.empty())out<<c;previous=c;}out<<g;}if(!previous.empty())out<<"\033[0m";out<<'\n';}
}
// Micro viewport: a fixed 80x24 window of 1 m cells centred on the micro world.
// It is read-only and derived purely from the grid, so it never perturbs a tick.
// Block stacks overlay as a count digit (ASCII parity with the SFML quads) and
// the right-hand glyph column reports the row's maximum surface height.
static void render_micro_map(const World& w,std::ostream& out) {
    const uint32_t full_w=uint32_t(w.grid.width())*micro_per_macro_axis;
    const uint32_t full_h=uint32_t(w.grid.height())*micro_per_macro_axis;
    out<<color("\033[1;36m")<<"MICRO "<<full_w<<'x'<<full_h<<" 1m cells | macro "<<w.width<<'x'<<w.height<<" | 10x10 micros per macro | . meadow , grass T shrub : dirt ^ rock ~ water = sand * ore ; herbs | 1-4 block stack | right column = max surface height"<<color("\033[0m")<<'\n';
    if(w.grid.empty()) { out<<"micro grid unavailable for this world\n"; return; }
    const int view_w=std::min<int>(80,int(full_w));
    const int view_h=std::min<int>(24,int(full_h));
    const int x0=std::max(0,int(full_w)/2-view_w/2);
    const int y0=std::max(0,int(full_h)/2-view_h/2);
    auto height_glyph=[](int height)->char{return height<10?char('0'+height):char('a'+height-10);};
    for(int y=y0;y<y0+view_h;++y) {
        const uint32_t macro_y=uint32_t(y)/micro_per_macro_axis;
        const uint16_t micro_y=uint16_t(uint32_t(y)%micro_per_macro_axis);
        int max_surface=0;
        for(int x=x0;x<x0+view_w;++x) {
            const uint32_t macro_x=uint32_t(x)/micro_per_macro_axis;
            const uint16_t micro_x=uint16_t(uint32_t(x)%micro_per_macro_axis);
            const uint32_t mi=WorldGrid::macro_index(uint16_t(macro_x),uint16_t(macro_y),w.grid.width());
            const MicroCell& cell=w.grid.micro_at(mi,micro_x,micro_y);
            if(int(micro_surface_height(cell))>max_surface)max_surface=int(micro_surface_height(cell));
            out<<micro_glyph(cell).glyph;
        }
        out<<" |"<<height_glyph(max_surface)<<'\n';
    }
}
void render_map(const World& w,std::ostream& out) { render_macro_map(w,out); }
void render_map(const World& w,std::ostream& out,ZoomLevel zoom) {
    switch(zoom) {
        case ZoomLevel::Micro: render_micro_map(w,out); break;
        case ZoomLevel::Macro: default: render_macro_map(w,out); break;
    }
}
void render_status(const World& w,std::ostream& out) {
    uint64_t energy=0;uint32_t stuck=0;for(Id id:w.active_agent_ids()){energy+=uint64_t(std::max(0,w.agents[id].energy));if(w.agents[id].destination!=invalid_id&&w.agents[id].travel_left==0)++stuck;}
    std::array<uint64_t,resource_kind_count> stocks{};for(const auto& l:w.locations)for(size_t k=0;k<resource_kind_count;++k)stocks[k]+=l.resources[k];
    uint64_t faction_food=0;for(const auto& f:w.factions)if(f.active)faction_food+=f.pooled[size_t(ResourceKind::Food)];
    out<<color("\033[1;36m")<<"SIMPLAT STATUS"<<color("\033[0m")<<"  seed="<<w.seed<<"  world="<<w.width<<'x'<<w.height<<"  tick="<<w.tick<<"  agents="<<w.living_count()<<"  factions="<<std::count_if(w.factions.begin(),w.factions.end(),[](const Faction& f){return f.active;})<<"  events="<<w.chronicle.size()<<"\n  avg_energy="<<(w.living_count()?energy/w.living_count():0)<<"  stuck_travel="<<stuck<<"  faction_food="<<faction_food<<"  world_stock:";for(size_t k=0;k<resource_kind_count;++k)out<<' '<<resource_name(ResourceKind(k))<<'='<<stocks[k];out<<"\n  hash="<<w.state_hash()<<'\n';
    uint32_t births=0,deaths=0,starvations=0,kills=0,settlements=0;for(size_t i=0;i<w.lore.size();++i){const auto&e=w.lore.at(i);if(e.type==uint16_t(EventType::Birth))++births;else if(e.type==uint16_t(EventType::Death)){++deaths;if(e.value==int32_t(EventType::Starvation))++starvations;}else if(e.type==uint16_t(EventType::Kill))++kills;else if(e.type==uint16_t(EventType::SettlementFounded))++settlements;}
    const uint32_t standing=uint32_t(std::count_if(w.locations.begin(),w.locations.end(),[](const Location& l){return l.settlement_level!=0;}));
    out<<"  history: births="<<births<<" deaths="<<deaths<<" starvation_deaths="<<starvations<<" kills="<<kills<<" settlements_founded="<<settlements<<" settlements_standing="<<standing<<'\n';
    for(const auto& e:w.mod_errors())out<<color("\033[31m")<<"mod error: "<<e<<color("\033[0m")<<'\n';
}
void render_event(const World& w,const Event& e,std::ostream& out) {
    const std::string actor=person(w,e.actor,e.actor_generation);out<<color("\033[90m")<<"t="<<e.tick<<color("\033[0m")<<' ';
    switch(EventType(e.type)) {
        case EventType::Gather:out<<actor<<" gathers "<<e.value<<' '<<resource_name(ResourceKind(std::min<Id>(e.origin,Id(resource_kind_count-1))))<<" at "<<place(w,e.subject);break;
        case EventType::Move:out<<actor<<" walks toward "<<place(w,e.subject)<<" (tile "<<e.x<<','<<e.y<<')';break;
        case EventType::MemoryTransfer:out<<actor<<" shares a rumor about "<<place(w,e.subject)<<" with "<<person(w,e.value>=0?Id(e.value):invalid_id,e.other_generation);break;
        case EventType::Share:out<<actor<<(e.origin<resource_kind_count?" shares resources with ":" shares energy with ")<<person(w,e.subject,e.subject_generation);break;
        case EventType::Conflict:out<<color("\033[33m")<<actor<<" clashes with "<<person(w,e.subject,e.subject_generation)<<" near "<<place(w,e.origin)<<color("\033[0m");break;
        case EventType::FactionFormed:out<<color("\033[35m")<<actor<<" and "<<person(w,e.value>=0?Id(e.value):invalid_id,e.other_generation)<<" found "<<faction(w,e.subject)<<color("\033[0m");break;
        case EventType::FactionJoined:out<<actor<<" joins "<<faction(w,e.subject);break;
        case EventType::Starvation:out<<color("\033[31m")<<actor<<" begins to starve at "<<place(w,e.subject)<<color("\033[0m");break;
        case EventType::ModError:out<<"mod #"<<e.actor<<" was disabled after an error";break;
        case EventType::LeaderChanged:out<<person(w,e.actor,e.actor_generation)<<" becomes leader of "<<faction(w,e.subject);break;
        case EventType::Birth:out<<color("\033[32m")<<"A new life, "<<person(w,e.subject,e.subject_generation)<<", is born to "<<actor<<" and "<<person(w,e.value>=0?Id(e.value):invalid_id,e.other_generation)<<" in "<<place(w,e.origin)<<color("\033[0m");break;
        case EventType::Death:{const char* cause=e.value==int32_t(EventType::Starvation)?"after prolonged starvation":(e.value==int32_t(EventType::FactionAttack)?"in a faction raid":(e.value==int32_t(EventType::Conflict)?"after a violent clash":"of old age"));out<<color("\033[31m")<<person(w,e.actor,e.actor_generation)<<" dies "<<cause<<" in "<<place(w,e.origin)<<color("\033[0m");break;}
        case EventType::Kill:out<<color("\033[31;1m")<<person(w,e.actor,e.actor_generation)<<" kills "<<person(w,e.subject,e.subject_generation)<<(e.value>=10?" after a long feud in ":" during a clash in ")<<place(w,e.origin)<<color("\033[0m");break;
        case EventType::FactionAttack:out<<color("\033[31;1m")<<actor<<" leads a raid against "<<faction(w,e.subject)<<" near "<<place(w,e.origin)<<color("\033[0m");break;
        case EventType::FactionDestroyed:out<<color("\033[31m")<<faction(w,e.subject)<<" collapses after its last member falls"<<color("\033[0m");break;
        case EventType::Trade:out<<color("\033[32m")<<actor<<" barters "<<resource_name(ResourceKind(std::min<int32_t>(e.value,int32_t(resource_kind_count-1))))<<" for "<<resource_name(ResourceKind(std::min<Id>(e.origin,Id(resource_kind_count-1))))<<" with "<<person(w,e.subject,e.subject_generation)<<color("\033[0m");break;
        case EventType::Theft:out<<color("\033[31m")<<actor<<" steals "<<resource_name(ResourceKind(std::clamp(e.value,0,int32_t(resource_kind_count-1))))<<" from "<<person(w,e.subject,e.subject_generation)<<" in "<<place(w,e.origin)<<color("\033[0m");break;
        case EventType::Defection:out<<color("\033[33m")<<actor<<" abandons "<<faction(w,e.subject)<<" after trust in its leadership breaks"<<color("\033[0m");break;
        case EventType::FactionCrisis:out<<color("\033[33m")<<faction(w,e.subject)<<" enters a supply crisis (stability "<<e.value<<")"<<color("\033[0m");break;
        case EventType::Craft:out<<color("\033[32m")<<actor<<" crafts "<<item_name(ItemKind(std::clamp(e.value,0,int32_t(item_kind_count-1))))<<" (skill "<<e.origin<<')'<<color("\033[0m");break;
        case EventType::Shortage:out<<color("\033[33m")<<"the "<<resource_name(ResourceKind(std::clamp(e.value,0,int32_t(resource_kind_count-1))))<<" stores run low at "<<place(w,e.subject)<<color("\033[0m");break;
        case EventType::SettlementFounded:out<<color("\033[35m")<<"a settlement takes root at "<<place(w,e.subject)<<color("\033[0m");break;
        case EventType::SettlementGrew:out<<color("\033[35m")<<"the settlement at "<<place(w,e.subject)<<" grows to tier "<<e.value<<color("\033[0m");break;
        case EventType::SettlementAbandoned:out<<color("\033[33m")<<"the settlement at "<<place(w,e.subject)<<" is abandoned"<<color("\033[0m");break;
        case EventType::TerritoryChanged:out<<color("\033[35m")<<"control of "<<place(w,e.origin)<<" shifts from "<<(e.value>=0&&size_t(e.value)<w.factions.size()?faction(w,Id(e.value)):"unclaimed ground")<<" to "<<(e.subject<w.factions.size()?faction(w,e.subject):"unclaimed ground")<<color("\033[0m");break;
        case EventType::FactionDecree:{const char* text=e.value==1?"calls for family growth and shared stores":(e.value==2?"urges its members to rally against outside rivals":"orders reserves rationed and guarded");out<<color("\033[35m")<<faction(w,e.subject)<<" issues a desperate decree: it "<<text<<color("\033[0m");break;}
        case EventType::Propaganda:out<<color("\033[33m")<<actor<<" persuades "<<person(w,e.subject,e.subject_generation)<<" to believe the faction's decree"<<color("\033[0m");break;
        case EventType::Migration:out<<actor<<" migrates from "<<place(w,e.origin)<<" toward "<<place(w,e.subject);break;
        case EventType::BlockPlaced:out<<actor<<" places "<<w.block_type_name(Id(e.value))<<" at "<<place(w,e.subject)<<" ("<<e.x<<','<<e.y<<')';break;
        case EventType::BlockRemoved:out<<actor<<" removes "<<w.block_type_name(Id(e.value))<<" at "<<place(w,e.subject)<<" ("<<e.x<<','<<e.y<<')';break;
        case EventType::Climbed:out<<actor<<" climbs to height "<<e.value<<" at "<<place(w,e.subject)<<" ("<<e.x<<','<<e.y<<')';break;
        case EventType::CityFormed:out<<color("\033[1;35m")<<"a closed ring of blocks at macro ("<<e.x<<','<<e.y<<") becomes "<<city_name(w.seed,CityId(e.subject))<<" with "<<e.value<<" residents"<<color("\033[0m");break;
        case EventType::CityAbandoned:out<<color("\033[33m")<<city_name(w.seed,CityId(e.subject))<<" is abandoned; its ring no longer holds"<<color("\033[0m");break;
        case EventType::SuburbFormed:out<<color("\033[35m")<<"a block cluster at macro ("<<e.x<<','<<e.y<<") becomes a suburb of "<<(e.origin<w.cities.size()?city_name(w.seed,CityId(e.origin)):"an unknown city")<<" ("<<e.value<<" built cells)"<<color("\033[0m");break;
        case EventType::SuburbAbandoned:out<<color("\033[33m")<<"a suburb of "<<(e.origin<w.cities.size()?city_name(w.seed,CityId(e.origin)):"an unknown city")<<" fades away"<<color("\033[0m");break;
        case EventType::MayorChanged:out<<(e.actor<w.agents.size()?actor:std::string("nobody"))<<" becomes mayor of "<<(e.subject<w.cities.size()?city_name(w.seed,CityId(e.subject)):"an unknown city");break;
        case EventType::ClayGathered:out<<actor<<" gathers "<<e.value<<" clay at micro ("<<e.x<<','<<e.y<<')';break;
        case EventType::StoneGathered:out<<actor<<" gathers "<<e.value<<" stone at micro ("<<e.x<<','<<e.y<<')';break;
        case EventType::BrickFired:out<<actor<<" fires bricks ("<<e.value<<" carried) at ("<<e.x<<','<<e.y<<')';break;
        case EventType::StructureCompleted:out<<color("\033[1;35m")<<actor<<" completes "<<(e.value>=0&&size_t(e.value)<w.blueprints().size()?w.blueprints()[size_t(e.value)].name:std::string("a structure"))<<" at macro ("<<e.x<<','<<e.y<<')'<<color("\033[0m");break;
        case EventType::Vision:{const Faith* seen=w.faith(FaithId(e.value));out<<color("\033[36m")<<actor<<" has a vision of "<<(seen?seen->object:"something nameless");
            if(e.subject<w.agents.size())out<<", seeing "<<person(w,e.subject,e.subject_generation);
            out<<" at "<<place(w,e.origin)<<color("\033[0m");break;}
        case EventType::FaithChanged:{const Faith* old_faith=w.faith(FaithId(e.origin));const Faith* new_faith=w.faith(FaithId(e.value));
            out<<color("\033[35m")<<actor<<" turns from "<<(old_faith?old_faith->name:"no faith")<<" to "<<(new_faith?new_faith->name:"no faith")<<color("\033[0m");break;}
        case EventType::Dialogue:{const DialogueFragment* fragment=w.dialogue_fragment(Id(e.value));
            if(fragment&&e.actor<w.agents.size()&&e.subject<w.agents.size())
                out<<color("\033[36m")<<actor<<" says to "<<person(w,e.subject,e.subject_generation)<<": \""<<dialogue_text(w,*fragment,size_t(e.dx),e.actor,e.subject)<<"\""<<color("\033[0m");
            else out<<actor<<" talks with "<<person(w,e.subject,e.subject_generation);
            break;}
        default:out<<"unrecognized event #"<<e.type;break;
    }out<<'\n';
}
void render_chronicle(const World& w,std::ostream& out,size_t limit,std::string_view filter) {
    size_t printed=0,territory_events=0;out<<color("\033[1;36m")<<"CHRONICLE"<<color("\033[0m")<<'\n';
    for(size_t i=w.chronicle.size();i>0&&printed<limit;--i){const Event& e=w.chronicle.at(i-1);const EventType t=EventType(e.type);if(filter=="faction"&&t==EventType::TerritoryChanged&&territory_events>=5)continue;const bool match=filter.empty()||(filter=="faction"&&(t==EventType::FactionFormed||t==EventType::FactionJoined||t==EventType::Defection||t==EventType::FactionCrisis||t==EventType::FactionDecree||t==EventType::Propaganda||t==EventType::LeaderChanged||t==EventType::FactionDestroyed||t==EventType::TerritoryChanged))||(filter=="social"&&(t==EventType::Share||t==EventType::MemoryTransfer||t==EventType::Propaganda||t==EventType::Conflict))||(filter=="conflict"&&(t==EventType::Conflict||t==EventType::Kill||t==EventType::Theft||t==EventType::FactionAttack))||(filter=="economy"&&(t==EventType::Gather||t==EventType::Trade||t==EventType::Craft||t==EventType::Shortage||t==EventType::Share||t==EventType::ClayGathered||t==EventType::BrickFired||t==EventType::StoneGathered))||(filter=="trade"&&t==EventType::Trade)||(filter=="rumor"&&(t==EventType::MemoryTransfer||t==EventType::Propaganda))||((filter=="move"||filter=="movement")&&(t==EventType::Move||t==EventType::Migration))||(filter=="gather"&&t==EventType::Gather)||((filter=="faith"||filter=="religion")&&(t==EventType::Vision||t==EventType::FaithChanged))||(filter=="dialogue"&&t==EventType::Dialogue);if(match){render_event(w,e,out);++printed;if(filter=="faction"&&t==EventType::TerritoryChanged)++territory_events;}}
    if(!printed)out<<"No recent events match filter '"<<filter<<"'.\n";
}
void render_story(const World& w,std::ostream& out,size_t limit) {
    limit=std::clamp<size_t>(limit,1,20);const uint64_t latest_year=w.tick?((w.tick-1)/360+1):1;const uint64_t first_year=latest_year>=limit?latest_year-limit+1:1;
    out<<color("\033[1;35m")<<"SIMPLAT: A CHRONICLE OF YEARS"<<color("\033[0m")<<"\n\n";bool any_year=false;
    auto high=[](const Event& e){const uint16_t t=e.type;if(t==uint16_t(EventType::SettlementFounded))return false;if(t==uint16_t(EventType::SettlementGrew))return e.value>=3;return t==uint16_t(EventType::FactionFormed)||t==uint16_t(EventType::FactionAttack)||t==uint16_t(EventType::FactionDestroyed)||t==uint16_t(EventType::FactionCrisis)||t==uint16_t(EventType::Defection)||t==uint16_t(EventType::Theft)||t==uint16_t(EventType::Trade)||t==uint16_t(EventType::Shortage)||t==uint16_t(EventType::Craft)||t==uint16_t(EventType::TerritoryChanged)||t==uint16_t(EventType::Kill)||t==uint16_t(EventType::Birth)||t==uint16_t(EventType::Death)||t==uint16_t(EventType::LeaderChanged)||t==uint16_t(EventType::SettlementAbandoned)||t==uint16_t(EventType::FactionDecree)||t==uint16_t(EventType::Propaganda)||t==uint16_t(EventType::Migration)||t==uint16_t(EventType::Vision)||t==uint16_t(EventType::FaithChanged);};
    for(uint64_t year=first_year;year<=latest_year;++year){size_t selected[8]{},n=0;size_t raids=0,crafts=0,shortages=0,trades=0,defections=0,territory=0,births=0,crises=0,thefts=0,deaths=0,kills=0,decrees=0,propaganda=0,migrations=0;
        // Keep the year's defining turns, not every repeated market exchange or loyalty change.
        for(size_t i=w.lore.size();i>0&&n<8;--i){const Event&e=w.lore.at(i-1);if(e.tick/360+1<year)break;if(e.tick/360+1!=year||!high(e))continue;
            if(e.type==uint16_t(EventType::FactionAttack)&&raids>=2)continue;
            if(e.type==uint16_t(EventType::FactionCrisis)&&crises>=1)continue;
            if(e.type==uint16_t(EventType::FactionDecree)&&decrees>=1)continue;
            if(e.type==uint16_t(EventType::Propaganda)&&propaganda>=1)continue;
            if(e.type==uint16_t(EventType::Migration)&&migrations>=1)continue;
            if(e.type==uint16_t(EventType::Craft)&&crafts>=1)continue;
            if(e.type==uint16_t(EventType::Shortage)&&shortages>=1)continue;
            if(e.type==uint16_t(EventType::Trade)&&trades>=1)continue;
            if(e.type==uint16_t(EventType::Theft)&&thefts>=1)continue;
            if(e.type==uint16_t(EventType::Death)&&deaths>=1)continue;
            if(e.type==uint16_t(EventType::Kill)&&kills>=1)continue;
            if(e.type==uint16_t(EventType::Defection)&&defections>=2)continue;
            if(e.type==uint16_t(EventType::TerritoryChanged)&&territory>=1)continue;
            if(e.type==uint16_t(EventType::Birth)&&births>=1)continue;
            if(e.type==uint16_t(EventType::FactionAttack))++raids;
            if(e.type==uint16_t(EventType::FactionCrisis))++crises;
            if(e.type==uint16_t(EventType::FactionDecree))++decrees;
            if(e.type==uint16_t(EventType::Propaganda))++propaganda;
            if(e.type==uint16_t(EventType::Migration))++migrations;
            if(e.type==uint16_t(EventType::Craft))++crafts;
            if(e.type==uint16_t(EventType::Shortage))++shortages;
            if(e.type==uint16_t(EventType::Trade))++trades;
            if(e.type==uint16_t(EventType::Theft))++thefts;
            if(e.type==uint16_t(EventType::Death))++deaths;
            if(e.type==uint16_t(EventType::Kill))++kills;
            if(e.type==uint16_t(EventType::Defection))++defections;
            if(e.type==uint16_t(EventType::TerritoryChanged))++territory;
            if(e.type==uint16_t(EventType::Birth))++births;
            selected[n++]=i-1;}
        if(!n)continue;if(any_year)out<<"\n\n";any_year=true;out<<color("\033[1;33m")<<"Year "<<year<<color("\033[0m")<<" — ";bool first=true;
        for(size_t k=n;k>0;--k){const Event&e=w.lore.at(selected[k-1]);if(!first){const uint16_t t=e.type;out<<((t==uint16_t(EventType::FactionAttack)||t==uint16_t(EventType::Kill)||t==uint16_t(EventType::Death))?" Before the year was out, ":((t==uint16_t(EventType::Defection)||t==uint16_t(EventType::FactionCrisis)||t==uint16_t(EventType::FactionDestroyed))?" In its wake, ":" Elsewhere, "));}first=false;
            switch(EventType(e.type)){
                case EventType::Birth:out<<person(w,e.subject,e.subject_generation)<<" was born in "<<place(w,e.origin)<<", binding two families to the same future.";break;
                case EventType::Death:out<<person(w,e.actor,e.actor_generation)<<" died in "<<place(w,e.origin)<<", leaving an absence that altered the lives around them.";break;
                case EventType::Kill:out<<person(w,e.actor,e.actor_generation)<<" killed "<<person(w,e.subject,e.subject_generation)<<(e.value>=10?" after a grudge hardened into vengeance.":" when a clash turned fatal.");break;
                case EventType::FactionFormed:out<<person(w,e.actor,e.actor_generation)<<" and an ally gathered their followers into "<<faction(w,e.subject)<<" at "<<place(w,e.origin)<<'.';break;
                case EventType::FactionAttack:out<<"Rivalry carried "<<person(w,e.actor,e.actor_generation)<<" against "<<faction(w,e.subject)<<" near "<<place(w,e.origin)<<", where stores and trust were both put at risk.";break;
                case EventType::FactionDestroyed:out<<faction(w,e.subject)<<(e.value==1?" dissolved under the weight of failing stores and loyalty.":" vanished after its last member fell.");break;
                case EventType::LeaderChanged:out<<person(w,e.actor,e.actor_generation)<<" took the lead of "<<faction(w,e.subject)<<", beginning a new balance of loyalties.";break;
                case EventType::Trade:out<<person(w,e.actor,e.actor_generation)<<" and "<<person(w,e.subject,e.subject_generation)<<" exchanged "<<resource_name(ResourceKind(std::clamp(e.value,0,int32_t(resource_kind_count-1))))<<" for "<<resource_name(ResourceKind(std::min<Id>(e.origin,Id(resource_kind_count-1))))<<", easing one shortage while binding a useful alliance.";break;
                case EventType::Theft:out<<person(w,e.actor,e.actor_generation)<<" stole "<<resource_name(ResourceKind(std::clamp(e.value,0,int32_t(resource_kind_count-1))))<<" from "<<person(w,e.subject,e.subject_generation)<<"; the loss turned suspicion into a lasting grudge.";break;
                case EventType::Defection:out<<person(w,e.actor,e.actor_generation)<<" left "<<faction(w,e.subject)<<", carrying their allegiance beyond its walls.";break;
                case EventType::FactionCrisis:out<<faction(w,e.subject)<<" entered a supply crisis, its stability reduced to "<<e.value<<" as members weighed whether to stay.";break;
                case EventType::Craft:{const auto item=ItemKind(std::clamp(e.value,0,int32_t(item_kind_count-1)));out<<person(w,e.actor,e.actor_generation)<<" shaped "<<(item==ItemKind::Ration?"a batch of ":"a ")<<(e.origin>=75?"remarkable ":"serviceable ")<<item_name(item)<<" from the region's gathered materials.";break;}
                case EventType::Shortage:out<<"A shortage of "<<resource_name(ResourceKind(std::clamp(e.value,0,int32_t(resource_kind_count-1))))<<" struck "<<place(w,e.subject)<<", sending people to search farther afield.";break;
                case EventType::TerritoryChanged:out<<"Control of "<<place(w,e.origin)<<" shifted from "<<(e.value>=0&&size_t(e.value)<w.factions.size()?faction(w,Id(e.value)):"unclaimed ground")<<" to "<<(e.subject<w.factions.size()?faction(w,e.subject):"unclaimed ground")<<", redrawing the local loyalties.";break;
                case EventType::SettlementFounded:out<<"Around a common hearth at "<<place(w,e.subject)<<", a camp of "<<e.value<<" people became a settlement.";break;
                case EventType::SettlementGrew:out<<"The settlement at "<<place(w,e.subject)<<" grew larger, raising new homes and drawing more lives together.";break;
                case EventType::SettlementAbandoned:out<<"The settlement at "<<place(w,e.subject)<<" emptied, its hearth cold and its paths returning to grass.";break;
                case EventType::CityFormed:out<<"A closed ring of placed blocks at macro ("<<e.x<<','<<e.y<<") became "<<city_name(w.seed,CityId(e.subject))<<", a city of "<<e.value<<" people.";break;
                case EventType::CityAbandoned:out<<city_name(w.seed,CityId(e.subject))<<" was abandoned, its ring broken and its streets left to the grass.";break;
                case EventType::SuburbFormed:out<<"A cluster of blocks outside the ring grew into a suburb of "<<(e.origin<w.cities.size()?city_name(w.seed,CityId(e.origin)):"a nearby city")<<".";break;
                case EventType::SuburbAbandoned:out<<"A suburb of "<<(e.origin<w.cities.size()?city_name(w.seed,CityId(e.origin)):"a nearby city")<<" faded as its blocks were taken away.";break;
                case EventType::MayorChanged:out<<(e.actor<w.agents.size()?person(w,e.actor,e.actor_generation):std::string("No one"))<<" took the mayor's seat of "<<(e.subject<w.cities.size()?city_name(w.seed,CityId(e.subject)):"a city")<<".";break;
                case EventType::StructureCompleted:out<<person(w,e.actor,e.actor_generation)<<" completed "<<(e.value>=0&&size_t(e.value)<w.blueprints().size()?w.blueprints()[size_t(e.value)].name:std::string("a structure"))<<", raising a new shell of brick in the city.";break;
                case EventType::Vision:{const Faith* seen=w.faith(FaithId(e.value));out<<person(w,e.actor,e.actor_generation)<<" dreamed of "<<(seen?seen->object:"something nameless");
                    if(e.subject<w.agents.size())out<<" and saw "<<person(w,e.subject,e.subject_generation)<<" in it";
                    out<<" near "<<place(w,e.origin)<<", and woke changed.";break;}
                case EventType::FaithChanged:{const Faith* old_faith=w.faith(FaithId(e.origin));const Faith* new_faith=w.faith(FaithId(e.value));
                    out<<person(w,e.actor,e.actor_generation)<<" turned from "<<(old_faith?old_faith->name:"no faith")<<" to "<<(new_faith?new_faith->name:"no faith")<<" after a vision.";break;}
                case EventType::FactionDecree:out<<faction(w,e.subject)<<(e.value==1?" answered its crisis by urging families to grow and stores to be shared.":(e.value==2?" answered its crisis with a call to rally against rivals.":" answered its crisis by rationing food and guarding its reserves."));break;
                case EventType::Propaganda:out<<person(w,e.actor,e.actor_generation)<<" carried "<<faction(w,e.origin)<<"'s decree to "<<person(w,e.subject,e.subject_generation)<<", whose loyalties shifted under the pressure.";break;
                case EventType::Migration:out<<person(w,e.actor,e.actor_generation)<<" left "<<place(w,e.origin)<<" and settled among the people of "<<place(w,e.subject)<<'.';break;
                default:break;
            }
        }
    }
    if(!any_year)out<<"No turning points have been recorded yet.";out<<"\n\n";
}
void inspect_agent(const World& w,Id id,std::ostream& out) {
    if(id>=w.agents.size()){out<<color("\033[31m")<<"error: agent id out of range\033[0m\n";return;}const Agent& a=w.agents[id];
    if(!a.active){out<<color("\033[31m")<<"Agent slot "<<id<<" is vacant (last generation "<<a.generation<<").\033[0m\n";return;}
    out<<color("\033[1;36m")<<agent_name(w.seed,id,a.generation)<<color("\033[0m")<<"\n  location: "<<place(w,a.location)<<" at tile "<<a.x<<','<<a.y;if(a.destination!=invalid_id)out<<" traveling to "<<place(w,a.destination)<<" ("<<a.travel_left<<" tiles left)";
    out<<"\n  age: "<<a.age<<"  energy: "<<a.energy<<"/"<<(80+int(a.core.endurance)/2)<<"  wounds: "<<a.wounds<<"\n  core: endurance="<<unsigned(a.core.endurance)<<" intellect="<<unsigned(a.core.intellect)<<" strength="<<unsigned(a.core.strength)<<" agility="<<unsigned(a.core.agility)<<" perception="<<unsigned(a.core.perception)<<"\n  traits:";for(size_t i=0;i<5;++i)out<<' '<<trait_name(i)<<'='<<unsigned(trait_value(a.traits,i));
    out<<"\n  materials: clay="<<a.clay<<" brick="<<a.brick<<" stone="<<a.stone;if(a.fire_timer)out<<" (firing, "<<a.fire_timer<<" ticks left)";
    out<<"\n  faith: ";if(a.faith==255||size_t(a.faith)>=w.faiths().size())out<<"none";else out<<w.faiths()[a.faith].name<<" ("<<w.faiths()[a.faith].object<<") devotion="<<unsigned(a.faith_devotion)<<" doubt="<<unsigned(a.faith_doubt);
    out<<"  goal: "<<short_goal_name(a.short_goal);if(a.dialogue_cooldown)out<<"  dialogue cooldown="<<a.dialogue_cooldown;
    out<<"\n  inventory:";for(size_t k=0;k<resource_kind_count;++k)out<<' '<<resource_name(ResourceKind(k))<<'='<<a.inventory[k];out<<"\n  crafted gear:";for(size_t k=0;k<item_kind_count;++k)out<<' '<<item_name(ItemKind(k))<<'='<<a.items[k];out<<"\n  faction: ";if(a.faction==invalid_id)out<<"none";else if(a.faction<w.factions.size())out<<color("\033[35m")<<faction(w,a.faction)<<color("\033[0m")<<", members "<<w.factions[a.faction].member_count;
    out<<"\n  relationships (trust / grudge / affinity):\n";auto rel=a.relations;std::sort(rel.begin(),rel.end(),[](const auto&x,const auto&y){return int(x.trust)+x.affinity-x.grudge>int(y.trust)+y.affinity-y.grudge;});bool any=false;for(const auto&r:rel)if(r.peer<w.agents.size()&&w.agents[r.peer].active){any=true;out<<"    "<<agent_name(w.seed,r.peer,w.agents[r.peer].generation)<<"  "<<r.trust<<" / "<<r.grudge<<" / "<<r.affinity<<'\n';}if(!any)out<<"    none yet\n";
    for(const auto& state:w.mod_state(id))out<<"  mod "<<state<<'\n';
}
void render_factions(const World& w,std::ostream& out) {
    out<<color("\033[1;36m")<<"FACTIONS"<<color("\033[0m")<<'\n';bool any=false;for(const auto& f:w.factions)if(f.active){any=true;out<<color("\033[35m")<<faction_name(w.seed,f.id)<<color("\033[0m")<<" leader="<<person(w,f.leader,f.leader<w.agents.size()?w.agents[f.leader].generation:0)<<" members="<<f.member_count<<" stability="<<f.stability<<"/1000 territory="<<std::accumulate(f.territory.begin(),f.territory.end(),uint32_t(0),[](uint32_t n,uint64_t bits){return n+std::popcount(bits);})<<" regions pool:";for(size_t k=0;k<resource_kind_count;++k)out<<' '<<resource_name(ResourceKind(k))<<'='<<f.pooled[k];out<<'\n';}if(!any)out<<"No factions have formed yet.\n";
}
std::string_view terrain_name(TerrainKind k) noexcept { constexpr std::array<std::string_view,7> n={"plains","forest","mountain","river","ford","ore vein","herb grove"};const size_t i=size_t(k);return i<n.size()?n[i]:"unknown"; }
char terrain_glyph(TerrainKind k) noexcept { switch(k){case TerrainKind::Plains:return '.';case TerrainKind::Forest:return 'T';case TerrainKind::Mountain:return '^';case TerrainKind::River:return '~';case TerrainKind::Ford:return '=';case TerrainKind::OreVein:return '*';case TerrainKind::HerbGrove:return ';';}return '?'; }

}
