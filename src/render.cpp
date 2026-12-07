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
namespace {
const char* trait_name(size_t i) { constexpr std::array<const char*,5> n={"greed","loyalty","cruelty","curiosity","trust"}; return n[i]; }
uint8_t trait_value(const Traits& t,size_t i) { constexpr std::array<uint8_t Traits::*,5> m={&Traits::greed,&Traits::loyalty,&Traits::cruelty,&Traits::curiosity,&Traits::trust}; return t.*m[i]; }
const char* color(const char* c) { return std::getenv("NO_COLOR")?"":c; }
std::string person(uint64_t seed,Id id,uint32_t gen) { return agent_name(seed,id,gen?gen:1); }
std::string person(const World& w,Id id,uint32_t gen) { return id<w.agents.size()?person(w.seed,id,gen?gen:w.agents[id].generation):"an unknown agent"; }
std::string place(const World& w,Id id) { return id<w.locations.size()?location_name(w.seed,id):"an unknown region"; }
std::string faction(const World& w,Id id) { return id<w.factions.size()?faction_name(w.seed,id):"a faction"; }
}
void render_map(const World& w,std::ostream& out) {
    auto ansi=[](char c)->const char*{switch(c){case '@':return "\033[1;37m";case '~':case '=':return "\033[34m";case 'T':return "\033[32m";case '^':return "\033[37m";case '*':return "\033[33m";case ';':return "\033[92m";case '#':return "\033[1;90m";case 'H':return "\033[1;35m";case 'h':return "\033[35m";case 'o':return "\033[1;33m";case 'O':return "\033[1;35m";case '+':return "\033[1;33m";case ':':return "\033[90m";default:return "\033[90m";}};
    out<<color("\033[1;36m")<<"WORLD "<<w.width<<'x'<<w.height<<" | . plains T forest ^ mountain ~ river = ford * ore ; herbs | o hearth O hall h/H dwelling : street # wall + gate @ agent"<<color("\033[0m")<<'\n';
    std::vector<char> cells(size_t(w.width)*w.height);for(uint16_t y=0;y<w.height;++y)for(uint16_t x=0;x<w.width;++x)cells[size_t(y)*w.width+x]=terrain_glyph(w.terrain_at(x,y));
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
    std::array<SettlementCell,128> layout{};
    for(Id sid=0;sid<w.locations.size();++sid){const size_t n=settlement_layout(w,sid,layout.data(),layout.size());for(size_t k=0;k<n;++k){const int x=int(w.locations[sid].settlement_x)+layout[k].dx,y=int(w.locations[sid].settlement_y)+layout[k].dy;if(x>=0&&y>=0&&x<w.width&&y<w.height)cells[size_t(y)*w.width+size_t(x)]=layout[k].glyph;}}
    const bool no_color=std::getenv("NO_COLOR")!=nullptr;for(uint16_t y=0;y<w.height;++y){const char* previous="";for(uint16_t x=0;x<w.width;++x){const char g=cells[size_t(y)*w.width+x];const char* c=no_color?"":ansi(g);if(c!=previous){if(*previous)out<<"\033[0m";if(*c)out<<c;previous=c;}out<<g;}if(*previous)out<<"\033[0m";out<<'\n';}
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
        default:out<<"unrecognized event #"<<e.type;break;
    }out<<'\n';
}
void render_chronicle(const World& w,std::ostream& out,size_t limit,std::string_view filter) {
    size_t printed=0,territory_events=0;out<<color("\033[1;36m")<<"CHRONICLE"<<color("\033[0m")<<'\n';
    for(size_t i=w.chronicle.size();i>0&&printed<limit;--i){const Event& e=w.chronicle.at(i-1);const EventType t=EventType(e.type);if(filter=="faction"&&t==EventType::TerritoryChanged&&territory_events>=5)continue;const bool match=filter.empty()||(filter=="faction"&&(t==EventType::FactionFormed||t==EventType::FactionJoined||t==EventType::Defection||t==EventType::FactionCrisis||t==EventType::FactionDecree||t==EventType::Propaganda||t==EventType::LeaderChanged||t==EventType::FactionDestroyed||t==EventType::TerritoryChanged))||(filter=="social"&&(t==EventType::Share||t==EventType::MemoryTransfer||t==EventType::Propaganda||t==EventType::Conflict))||(filter=="conflict"&&(t==EventType::Conflict||t==EventType::Kill||t==EventType::Theft||t==EventType::FactionAttack))||(filter=="economy"&&(t==EventType::Gather||t==EventType::Trade||t==EventType::Craft||t==EventType::Shortage||t==EventType::Share))||(filter=="trade"&&t==EventType::Trade)||(filter=="rumor"&&(t==EventType::MemoryTransfer||t==EventType::Propaganda))||((filter=="move"||filter=="movement")&&(t==EventType::Move||t==EventType::Migration))||(filter=="gather"&&t==EventType::Gather);if(match){render_event(w,e,out);++printed;if(filter=="faction"&&t==EventType::TerritoryChanged)++territory_events;}}
    if(!printed)out<<"No recent events match filter '"<<filter<<"'.\n";
}
void render_story(const World& w,std::ostream& out,size_t limit) {
    limit=std::clamp<size_t>(limit,1,20);const uint64_t latest_year=w.tick?((w.tick-1)/360+1):1;const uint64_t first_year=latest_year>=limit?latest_year-limit+1:1;
    out<<color("\033[1;35m")<<"SIMPLAT: A CHRONICLE OF YEARS"<<color("\033[0m")<<"\n\n";bool any_year=false;
    auto high=[](const Event& e){const uint16_t t=e.type;if(t==uint16_t(EventType::SettlementFounded))return false;if(t==uint16_t(EventType::SettlementGrew))return e.value>=3;return t==uint16_t(EventType::FactionFormed)||t==uint16_t(EventType::FactionAttack)||t==uint16_t(EventType::FactionDestroyed)||t==uint16_t(EventType::FactionCrisis)||t==uint16_t(EventType::Defection)||t==uint16_t(EventType::Theft)||t==uint16_t(EventType::Trade)||t==uint16_t(EventType::Shortage)||t==uint16_t(EventType::Craft)||t==uint16_t(EventType::TerritoryChanged)||t==uint16_t(EventType::Kill)||t==uint16_t(EventType::Birth)||t==uint16_t(EventType::Death)||t==uint16_t(EventType::LeaderChanged)||t==uint16_t(EventType::SettlementAbandoned)||t==uint16_t(EventType::FactionDecree)||t==uint16_t(EventType::Propaganda)||t==uint16_t(EventType::Migration);};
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
