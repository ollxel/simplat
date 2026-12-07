#include "sim/view.hpp"
#include "sim/settlement.hpp"
#include <SFML/Graphics.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace sim {
namespace {
constexpr uint8_t no_color=255;
struct Cell { char glyph{}; uint8_t color{no_color}; uint8_t priority{}; Id agent{invalid_id}; };
const std::array<sf::Color,12> palette={
    sf::Color(194,191,35),sf::Color(112,112,112),sf::Color(35,95,190),sf::Color(255,215,55),
    sf::Color(75,220,110),sf::Color(90,220,255),sf::Color(255,170,40),sf::Color(240,240,240),
    sf::Color(255,90,90),sf::Color(100,220,180),sf::Color(185,110,255),sf::Color(250,250,250)
};
constexpr uint8_t ground_color=0,stone_color=1,water_color=2,resource_color=3,agent_color_base=7,faction_color=10;

bool load_font(sf::Font& font) {
    constexpr const char* paths[]={"/System/Library/Fonts/Menlo.ttc","/System/Library/Fonts/Monaco.ttf","/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf","C:/Windows/Fonts/consola.ttf"};
    for(const char* path:paths)if(font.openFromFile(path))return true;
    return false;
}
void put(std::vector<Cell>& map,int width,int height,int x,int y,char glyph,uint8_t color,uint8_t priority,Id agent=invalid_id) {
    if(x<0||y<0||x>=width||y>=height)return;
    Cell& c=map[size_t(y)*width+size_t(x)];if(priority>=c.priority)c={glyph,color,priority,agent};
}
const char* faction_title(const World& world,Id id) {
    static thread_local std::string name;
    if(id>=world.factions.size())return "none";
    name=faction_name(world.seed,id);return name.c_str();
}
}

void run_view(World& world) {
    sf::Font font;if(!load_font(font)){std::cerr<<"Missing monospace font (Menlo/Monaco/DejaVu Mono/Consolas).\n";return;}font.setSmooth(false);
    const sf::VideoMode desktop=sf::VideoMode::getDesktopMode();sf::RenderWindow window(desktop,"",sf::Style::None,sf::State::Fullscreen);
    window.setVerticalSyncEnabled(true);window.setFramerateLimit(30);window.setMouseCursorVisible(true);
    unsigned font_size=12;int camera_x=0,camera_y=0;bool paused=false,quit=false,dragging=false,initial_focus=false;uint32_t speed=1;sf::Vector2i last_mouse{};Id last_settlement=invalid_id;

    while(window.isOpen()&&!quit) {
        const float cell_w=std::max(1.f,font.getGlyph('M',font_size,false).advance),line_h=std::max(1.f,font.getLineSpacing(font_size));
        const int view_cols=std::max(1,int(float(desktop.size.x)/cell_w));const int view_rows=std::max(2,int(float(desktop.size.y)/line_h));
        const int map_rows=view_rows-1;const float origin_x=0.f,origin_y=0.f;
        // Settlements emerge from local rules, often after launch. Keep watching
        // for the first one until it appears, unless the player has panned away.
        if(!initial_focus){if(camera_x!=0||camera_y!=0)initial_focus=true;else for(Id id=0;id<world.locations.size();++id)if(world.locations[id].settlement_level){last_settlement=id;camera_x=int(world.locations[id].settlement_x)-view_cols/2;camera_y=int(world.locations[id].settlement_y)-map_rows/2;initial_focus=true;break;}}
        camera_x=std::clamp(camera_x,0,std::max(0,int(world.width)-view_cols));camera_y=std::clamp(camera_y,0,std::max(0,int(world.height)-map_rows));
        while(const auto event=window.pollEvent()) {
            if(event->is<sf::Event::Closed>()){quit=true;break;}
            if(const auto* key=event->getIf<sf::Event::KeyPressed>())switch(key->code){
                case sf::Keyboard::Key::Escape:case sf::Keyboard::Key::Q:quit=true;break;
                case sf::Keyboard::Key::Space:paused=!paused;break;
                case sf::Keyboard::Key::N:paused=true;world.step();break;
                case sf::Keyboard::Key::Equal:case sf::Keyboard::Key::Add:font_size=std::min(32U,font_size+2);break;
                case sf::Keyboard::Key::Hyphen:case sf::Keyboard::Key::Subtract:font_size=std::max(8U,font_size>2?font_size-2:8);break;
                case sf::Keyboard::Key::Tab:{for(size_t k=0;k<world.locations.size();++k){const Id id=Id((size_t(last_settlement)+1+k)%world.locations.size());if(world.locations[id].settlement_level){last_settlement=id;camera_x=int(world.locations[id].settlement_x)-view_cols/2;camera_y=int(world.locations[id].settlement_y)-map_rows/2;break;}}break;}
                case sf::Keyboard::Key::Home:camera_x=std::max(0,int(world.width)/2-view_cols/2);camera_y=std::max(0,int(world.height)/2-map_rows/2);break;
                default:break;
            }
            if(const auto* wheel=event->getIf<sf::Event::MouseWheelScrolled>()){if(wheel->delta>0)font_size=std::min(32U,font_size+2);else font_size=std::max(8U,font_size>2?font_size-2:8);}
            if(const auto* button=event->getIf<sf::Event::MouseButtonPressed>()){if(button->button==sf::Mouse::Button::Left){dragging=true;last_mouse=button->position;}}
            if(const auto* button=event->getIf<sf::Event::MouseButtonReleased>())if(button->button==sf::Mouse::Button::Left)dragging=false;
            if(const auto* motion=event->getIf<sf::Event::MouseMoved>()){if(dragging){camera_x-=int(std::lround(float(motion->position.x-last_mouse.x)/cell_w));camera_y-=int(std::lround(float(motion->position.y-last_mouse.y)/line_h));last_mouse=motion->position;}}
        }
        if(quit)break;
        if(sf::Keyboard::isKeyPressed(sf::Keyboard::Key::Left)||sf::Keyboard::isKeyPressed(sf::Keyboard::Key::A))camera_x-=2;
        if(sf::Keyboard::isKeyPressed(sf::Keyboard::Key::Right)||sf::Keyboard::isKeyPressed(sf::Keyboard::Key::D))camera_x+=2;
        if(sf::Keyboard::isKeyPressed(sf::Keyboard::Key::Up)||sf::Keyboard::isKeyPressed(sf::Keyboard::Key::W))camera_y-=2;
        if(sf::Keyboard::isKeyPressed(sf::Keyboard::Key::Down)||sf::Keyboard::isKeyPressed(sf::Keyboard::Key::S))camera_y+=2;
        camera_x=std::clamp(camera_x,0,std::max(0,int(world.width)-view_cols));camera_y=std::clamp(camera_y,0,std::max(0,int(world.height)-map_rows));
        if(!paused)world.step(speed);

        std::vector<Cell> map(size_t(view_cols)*map_rows);
        for(int sy=0;sy<map_rows;++sy)for(int sx=0;sx<view_cols;++sx){const int wx=camera_x+sx,wy=camera_y+sy;if(wx>=world.width||wy>=world.height)continue;const TerrainKind kind=world.terrain_at(uint16_t(wx),uint16_t(wy));uint8_t color=ground_color;if(kind==TerrainKind::Mountain)color=stone_color;else if(kind==TerrainKind::OreVein)color=resource_color;else if(kind==TerrainKind::River||kind==TerrainKind::Ford)color=water_color;else if(kind==TerrainKind::Forest||kind==TerrainKind::HerbGrove)color=4;put(map,view_cols,map_rows,sx,sy,terrain_glyph(kind),color,1);}

        // Roads connect settlements via deterministic nearest-neighbor links,
        // drawn below agents so crowds never hide the street. Rivers, fords,
        // and mountains are never built over.
        auto passable=[&](int wx,int wy){const TerrainKind ground=world.terrain_at(uint16_t(wx),uint16_t(wy));return ground!=TerrainKind::River&&ground!=TerrainKind::Ford&&ground!=TerrainKind::Mountain;};
        auto path_put=[&](int sx,int sy){if(sx<0||sy<0||sx>=view_cols||sy>=map_rows)return;const int wx=camera_x+sx,wy=camera_y+sy;if(!passable(wx,wy))return;put(map,view_cols,map_rows,sx,sy,':',faction_color,3);};
        auto walk_road=[&](int x0,int y0,int x1,int y1){int dx=std::abs(x1-x0),dy=std::abs(y1-y0);int sx=x0<x1?1:-1,sy=y0<y1?1:-1,err=dx-dy;for(;;){path_put(x0-camera_x,y0-camera_y);if(x0==x1&&y0==y1)break;int e2=2*err;if(e2>-dy){err-=dy;x0+=sx;}if(e2<dx){err+=dx;y0+=sy;}}};
        {
            std::array<RoadSegment,64> roads{};
            const size_t nr=settlement_roads(world,roads.data(),roads.size());
            for(size_t k=0;k<nr;++k)walk_road(roads[k].x1,roads[k].y1,roads[k].x2,roads[k].y2);
        }
        const uint64_t shown_tick=world.tick?world.tick-1:0;
        for(size_t i=world.chronicle.size();i>0;--i){const Event&e=world.chronicle.at(i-1);if(e.tick>shown_tick)continue;if(shown_tick-e.tick>2)break;if(e.actor>=world.agents.size())continue;const char* mark=nullptr;uint8_t color=6;if(e.type==uint16_t(EventType::Gather)){mark="+";color=4;}else if(e.type==uint16_t(EventType::Conflict)||e.type==uint16_t(EventType::Starvation)){mark="!";color=8;}else if(e.type==uint16_t(EventType::Share)){mark="&";color=9;}else if(e.type==uint16_t(EventType::FactionFormed)||e.type==uint16_t(EventType::FactionJoined)||e.type==uint16_t(EventType::FactionDecree)){mark="&";color=faction_color;}if(mark)put(map,view_cols,map_rows,int(e.x)-camera_x,int(e.y)-camera_y,*mark,color,4);}
        for(Id id:world.active_agent_ids()){const Agent&a=world.agents[id];const uint8_t color=a.faction==invalid_id?uint8_t(agent_color_base+id%5):uint8_t(agent_color_base+a.faction%5);put(map,view_cols,map_rows,int(a.x)-camera_x,int(a.y)-camera_y,'@',color,5,id);}
        std::array<SettlementCell,128> layout{};
        for(Id sid=0;sid<world.locations.size();++sid){const auto& loc=world.locations[sid];if(!loc.settlement_level)continue;const int cx=int(loc.settlement_x)-camera_x,cy=int(loc.settlement_y)-camera_y;if(cx< -14||cy< -14||cx>=view_cols+14||cy>=map_rows+14)continue;const uint8_t tint=loc.faction_owner<world.factions.size()?uint8_t(agent_color_base+loc.faction_owner%5):faction_color;const size_t n=settlement_layout(world,sid,layout.data(),layout.size());for(size_t k=0;k<n;++k){char glyph=layout[k].glyph;uint8_t color=tint;if(glyph=='o'||glyph=='+')color=3;else if(glyph==':')color=1;else if(glyph=='#')color=7;put(map,view_cols,map_rows,cx+layout[k].dx,cy+layout[k].dy,glyph,color,6);}}

        size_t standing=0;for(const auto& loc:world.locations)if(loc.settlement_level)++standing;
        std::string footer="tick "+std::to_string(world.tick)+"  seed "+std::to_string(world.seed)+"  settlements "+std::to_string(standing)+"  WASD/arrows pan  drag pan  wheel/+/- zoom  Tab settlement  Space pause  N step  Q quit";
        const auto mouse=sf::Mouse::getPosition(window);const int hx=camera_x+int(float(mouse.x)/cell_w),hy=camera_y+int(float(mouse.y)/line_h);
        if(mouse.x>=0&&mouse.y>=0&&mouse.y<int(line_h*map_rows)&&hx<world.width&&hy<world.height){const TerrainKind kind=world.terrain_at(uint16_t(hx),uint16_t(hy));const Id region=world.region_at(uint16_t(hx),uint16_t(hy));std::ostringstream s;s<<"("<<hx<<','<<hy<<") "<<terrain_name(kind)<<" biome="<<terrain_name(world.locations[region].biome)<<" region="<<location_name(world.seed,region)<<" stock[f="<<world.locations[region].resources[0]<<" o="<<world.locations[region].resources[1]<<" t="<<world.locations[region].resources[2]<<" h="<<world.locations[region].resources[3]<<"] settlement="<<unsigned(world.locations[region].settlement_level)<<" owner="<<faction_title(world,world.locations[region].faction_owner);
            const Cell& c=map[size_t(hy-camera_y)*view_cols+size_t(hx-camera_x)];if(c.agent<world.agents.size()){const Agent&a=world.agents[c.agent];s<<" @"<<agent_name(world.seed,c.agent,a.generation)<<'#'<<c.agent<<" faction="<<faction_title(world,a.faction);if(a.destination<world.locations.size())s<<" action=travel goal="<<location_name(world.seed,a.destination);else s<<" action="<<(a.energy<45?"recover":"local work")<<" goal=survive and gather";}footer=s.str();}

        window.clear(sf::Color::Black);std::array<std::string,12> layers;std::array<bool,12> used{};
        for(int y=0;y<map_rows;++y){for(auto&line:layers)line.clear();used.fill(false);for(int x=0;x<view_cols;++x){const Cell&c=map[size_t(y)*view_cols+x];if(c.glyph&&c.color<layers.size()){if(layers[c.color].empty())layers[c.color].resize(view_cols,' ');layers[c.color][size_t(x)]=c.glyph;used[c.color]=true;}}for(size_t color=0;color<layers.size();++color)if(used[color]){sf::Text row(font,layers[color],font_size);row.setFillColor(palette[color]);row.setPosition({origin_x,origin_y+float(y)*line_h});window.draw(row);}}
        sf::Text status(font,footer,font_size);status.setFillColor(sf::Color(210,210,210));status.setPosition({0.f,float(map_rows)*line_h});window.draw(status);window.display();
    }
    window.close();
}
}
