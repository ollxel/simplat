#include "sim/view.hpp"
#include "sim/engine.hpp"
#include "sim/render.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <csignal>
#include <cstdint>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>
#include <vector>

namespace sim {
namespace {
volatile std::sig_atomic_t exit_requested=0;
void request_exit(int) { exit_requested=1; }

class TerminalSession {
public:
    TerminalSession() {
        if(!isatty(STDIN_FILENO)||!isatty(STDOUT_FILENO)||tcgetattr(STDIN_FILENO,&saved_)!=0)return;
        termios raw=saved_;raw.c_lflag&=tcflag_t(~(ICANON|ECHO));raw.c_iflag&=tcflag_t(~(IXON|ICRNL));
        raw.c_cc[VMIN]=0;raw.c_cc[VTIME]=0;
        if(tcsetattr(STDIN_FILENO,TCSAFLUSH,&raw)!=0)return;
        struct sigaction action{};action.sa_handler=request_exit;sigemptyset(&action.sa_mask);action.sa_flags=0;
        sigaction(SIGINT,&action,&old_int_);sigaction(SIGTERM,&action,&old_term_);sigaction(SIGHUP,&action,&old_hup_);
        active_=true;exit_requested=0;constexpr char enter[]="\033[?1049h\033[?25l\033[2J\033[H";write(STDOUT_FILENO,enter,sizeof(enter)-1);
    }
    ~TerminalSession(){
        if(!active_)return;
        constexpr char leave[]="\033[0m\033[?25h\033[?1049l";write(STDOUT_FILENO,leave,sizeof(leave)-1);
        tcsetattr(STDIN_FILENO,TCSAFLUSH,&saved_);sigaction(SIGINT,&old_int_,nullptr);sigaction(SIGTERM,&old_term_,nullptr);sigaction(SIGHUP,&old_hup_,nullptr);
    }
    bool active()const noexcept{return active_;}
private:
    termios saved_{};struct sigaction old_int_{},old_term_{},old_hup_{};bool active_{};
};

struct TerminalSize {int cols{80},rows{24};};
TerminalSize terminal_size() noexcept {winsize ws{};if(ioctl(STDOUT_FILENO,TIOCGWINSZ,&ws)==0&&ws.ws_col&&ws.ws_row)return {int(ws.ws_col),int(ws.ws_row)};return {};}
const char* terrain_name(Terrain t) noexcept {switch(t){case Terrain::Ground:return "ground";case Terrain::Bush:return "bush";case Terrain::Tree:return "tree";case Terrain::Boulder:return "boulder";case Terrain::Water:return "water";}return "unknown";}
int clan_color(uint32_t clan) noexcept{return 16+int((uint64_t(clan)*53+29)%216);}
int nutrient_background(const Cell& c) noexcept{if(c.terrain==Terrain::Water)return 17;if(c.block==BlockType::Wall)return 238;if(c.energy>1600)return 28;if(c.energy>400)return 22;if(c.fertility>=3)return 22;if(c.fertility)return 234;return 236;}
int nutrient_foreground(const Cell& c) noexcept{if(c.block==BlockType::Wall)return 250;if(c.block==BlockType::Battery)return 220;if(c.block==BlockType::Generator)return 51;if(c.terrain==Terrain::Water)return 117;if(c.terrain==Terrain::Tree)return 94;if(c.terrain==Terrain::Boulder)return 250;if(c.energy>1600)return 46;if(c.energy>400||c.fertility)return 40;return 250;}
int agent_background(const World& world,Id id) noexcept{if(world.energy[id]<world.max_energy[id]/4)return 52;if(world.energy[id]>world.max_energy[id]*3/4)return 22;return 236;}
char base36(uint32_t value) noexcept{value%=36;return value<10?char('0'+value):char('A'+value-10);}
char energy_band(uint32_t energy,uint32_t capacity) noexcept{if(!energy)return '0';return char('0'+std::clamp<uint32_t>(uint32_t((uint64_t(energy)*9)/std::max(1u,capacity))+1,1,9));}
void format_tile(const World& world,const Cell& c,Id agent,int scale,char (&text)[3],int& fg,int& bg) noexcept {
    text[0]=text[1]=text[2]=' ';fg=nutrient_foreground(c);bg=nutrient_background(c);
    if(agent!=invalid_id){text[0]='@';if(scale>1)text[1]=base36(world.clan_id[agent]);if(scale>2)text[2]=world.energy[agent]<world.max_energy[agent]/4?'H':world.energy[agent]>world.max_energy[agent]*3/4?'S':'F';fg=clan_color(world.clan_id[agent]);bg=agent_background(world,agent);return;}
    if(c.block==BlockType::Wall){text[0]='#';if(scale>1)text[1]='W';if(scale>2)text[2]=energy_band(c.block_hp,world.parameters.wall_hp);return;}
    if(c.block==BlockType::Battery){text[0]='$';if(scale>1)text[1]=energy_band(c.block_energy,world.parameters.battery_capacity);if(scale>2)text[2]='B';return;}
    if(c.block==BlockType::Generator){text[0]='G';if(scale>1)text[1]=c.generator_active?'+':energy_band(c.generator_progress,world.parameters.generator_build_cost);if(scale>2)text[2]=energy_band(c.block_energy,world.parameters.generator_capacity);return;}
    if(c.energy){text[0]='+';if(scale>1)text[1]=energy_band(c.energy,5000);if(scale>2)text[2]='N';return;}
    char glyph='?';switch(c.terrain){case Terrain::Ground:glyph='.';break;case Terrain::Bush:glyph=',';break;case Terrain::Tree:glyph='T';break;case Terrain::Boulder:glyph='O';break;case Terrain::Water:glyph='~';break;}
    text[0]=glyph;if(scale>2)text[0]=c.terrain==Terrain::Ground?'G':c.terrain==Terrain::Bush?'B':glyph;
}
void set_ansi_cell(std::string& out,int foreground,int background){out+="\033[38;5;";out+=std::to_string(foreground);out+=";48;5;";out+=std::to_string(background);out+='m';}
void append_clipped(std::string& out,std::string_view text,int width) {
    const size_t count=std::min(text.size(),size_t(std::max(0,width)));out.append(text.data(),count);out.append(size_t(std::max(0,width)-int(count)),' ');
}
size_t append_wrapped(std::string& out,std::string_view text,int width,size_t max_lines) {
    const size_t limit=size_t(std::max(1,width));size_t lines=0;
    while(!text.empty()&&lines<max_lines){size_t take=std::min(limit,text.size());if(take<text.size()){const size_t space=text.rfind(' ',take);if(space!=std::string_view::npos&&space>0)take=space;}out.append(text.data(),take);out.append(limit-take,' ');out+='\n';text.remove_prefix(take);while(!text.empty()&&text.front()==' ')text.remove_prefix(1);++lines;}
    while(lines<max_lines){out.append(limit,' ');out+='\n';++lines;}return lines;
}
void clamp_camera(const World& world,int view_w,int view_h,int& x,int& y) noexcept {
    x=std::clamp(x,0,std::max(0,int(world.width)-view_w));y=std::clamp(y,0,std::max(0,int(world.height)-view_h));
}
bool parse_count(std::string_view s,uint32_t& result) noexcept {
    uint64_t value{};const auto parsed=std::from_chars(s.data(),s.data()+s.size(),value);
    if(parsed.ec!=std::errc{}||parsed.ptr!=s.data()+s.size()||value>UINT32_MAX)return false;result=uint32_t(value);return true;
}
void stream_page(std::string_view title,std::ostringstream& content,std::vector<std::string>& lines) {
    lines.clear();lines.emplace_back(title);std::istringstream input(content.str());std::string line;
    while(std::getline(input,line))lines.push_back(std::move(line));
    if(lines.size()==1)lines.emplace_back("(empty)");
}
}

void run_view(World& world) {
    if(world.cells.empty())return;
    TerminalSession terminal;if(!terminal.active()){std::cerr<<"TUI requires an interactive terminal on stdin and stdout.\n";return;}
    int selected_x=int(world.width)/2,selected_y=int(world.height)/2;int camera_x=selected_x-36,camera_y=selected_y-9;
    constexpr int speed_levels[6]={1,2,4,8,16,32};int speed_index=0;
    int view_w=72,view_h=18,tile_scale=1;bool paused=false,command_mode=false,page_mode=false,step_requested=false,redraw=true;uint32_t run_remaining=0;size_t page_offset=0;
    std::string command,notice="Terminal ASCII viewport ready. Type :help for commands.";
    std::vector<std::string> page_lines;std::vector<Id> agent_at(world.cells.size(),invalid_id);
    auto show_page=[&](std::string_view title,std::ostringstream& text){stream_page(title,text,page_lines);page_mode=true;page_offset=0;};
    auto execute=[&](std::string_view input){
        while(!input.empty()&&input.front()==' ')input.remove_prefix(1);const size_t split=input.find(' ');const std::string_view op=input.substr(0,split);std::string_view arg=split==input.npos?std::string_view{}:input.substr(split+1);
        uint32_t count=0;
        if(op=="help"){
            std::ostringstream s;s<<"Controls\n  p or Space pause/resume; n advances one tick\n  arrows or HJKL move the inspection cursor\n  WASD pans; + / - magnifies cells; [ / ] selects 1x..32x speed\n  : enters a command; q returns to the CLI\n\nCommands\n  step [N] | run [N] | pause | resume | status | map\n  inspect ID | story [N] | brain | log [N] | save PATH | load PATH | quit\n";show_page("simplat swarm controls",s);return;
        }
        if(op=="quit"||op=="q"){exit_requested=1;return;}
        if(op=="pause"){paused=true;run_remaining=0;notice="Paused.";return;}
        if(op=="resume"){paused=false;notice="Running.";return;}
        if(op=="step"||op=="run"){
            count=op=="step"?1:1000;if(!arg.empty()&&!parse_count(arg,count)){notice="Expected a non-negative tick count.";return;}
            if(op=="step"){world.step(count);paused=true;run_remaining=0;}
            else {run_remaining=count;speed_index=5;paused=count==0;}
            notice=op=="step"?"Stepped simulation.":"Running requested tick count.";return;
        }
        if(op=="status"){std::ostringstream s;render_status(world,s);show_page("status",s);return;}
        if(op=="map"){std::ostringstream s;render_map(world,s);show_page("world map",s);return;}
        if(op=="story"||op=="log"){
            count=op=="story"?10:20;if(!arg.empty()&&!parse_count(arg,count)){notice="Expected a non-negative line/year count.";return;}
            std::ostringstream s;if(op=="story")render_story(world,s,count);else render_chronicle(world,s,count);show_page(op,s);return;
        }
        if(op=="brain"){std::ostringstream s;world.log_mods(s);show_page("recurrent brain diagnostics",s);return;}
        if(op=="inspect"){
            if(!parse_count(arg,count)){notice="Usage: inspect ID";return;}std::ostringstream s;inspect_agent(world,count,s);show_page("agent inspection",s);return;
        }
        if(op=="save"||op=="load"){
            if(arg.empty()){notice=op=="save"?"Usage: save PATH":"Usage: load PATH";return;}
            std::string error;const bool ok=op=="save"?world.save(std::string(arg),error):world.load(std::string(arg),error);
            notice=ok?(op=="save"?"Snapshot saved.":"Snapshot loaded."):"Error: "+error;
            if(ok&&op=="load"){agent_at.assign(world.cells.size(),invalid_id);selected_x=std::clamp(selected_x,0,int(world.width)-1);selected_y=std::clamp(selected_y,0,int(world.height)-1);clamp_camera(world,view_w,view_h,camera_x,camera_y);}return;
        }
        notice="Unknown command. Type :help.";
    };

    while(!exit_requested){
        const TerminalSize size=terminal_size();const int screen_w=std::max(20,size.cols),screen_h=std::max(10,size.rows);
        view_w=std::clamp((screen_w-2)/tile_scale,1,int(world.width));view_h=std::clamp(screen_h-8,1,int(world.height));
        if(!page_mode&&!command_mode){
            if(step_requested){world.step();step_requested=false;redraw=true;}
            else if(!paused){const uint32_t step=run_remaining?std::min<uint32_t>(run_remaining,uint32_t(speed_levels[speed_index])):uint32_t(speed_levels[speed_index]);world.step(step);redraw=true;if(run_remaining){run_remaining-=step;if(!run_remaining)paused=true;}}
        }
        clamp_camera(world,view_w,view_h,camera_x,camera_y);
        selected_x=std::clamp(selected_x,0,int(world.width)-1);selected_y=std::clamp(selected_y,0,int(world.height)-1);
        if(selected_x<camera_x)camera_x=selected_x;else if(selected_x>=camera_x+view_w)camera_x=selected_x-view_w+1;
        if(selected_y<camera_y)camera_y=selected_y;else if(selected_y>=camera_y+view_h)camera_y=selected_y-view_h+1;
        clamp_camera(world,view_w,view_h,camera_x,camera_y);

        if(redraw){
        std::string frame;frame.reserve(size_t(screen_w)*size_t(screen_h)*12);frame+="\033[H\033[2J";
        if(page_mode){
            const size_t visible=size_t(screen_h-2);for(size_t row=0;row<visible;++row){const size_t index=page_offset+row;if(index<page_lines.size())append_clipped(frame,page_lines[index],screen_w);else frame.append(size_t(screen_w),' ');frame+='\n';}
            frame+="\033[36m";append_clipped(frame,"j/k or arrows scroll | q or Esc returns to viewport",screen_w);frame+="\033[0m";
        }else{
            std::fill(agent_at.begin(),agent_at.end(),invalid_id);
            for(Id id=0;id<world.alive.size();++id)if(world.alive[id]&&world.inside(world.pos_x[id],world.pos_y[id]))agent_at[size_t(world.pos_y[id])*world.width+size_t(world.pos_x[id])]=id;
            std::ostringstream status;status<<"simplat SWARM  tick="<<world.tick<<"  pop="<<world.living_count()<<"/"<<world.agent_capacity()<<"  seed="<<world.seed<<"  ";
            status<<(paused?"PAUSED":"RUNNING")<<" speed="<<speed_levels[speed_index]<<"x  zoom="<<tile_scale<<"x  view="<<view_w<<'x'<<view_h<<"  camera=("<<camera_x<<','<<camera_y<<')';
            frame+="\033[1;33m";append_clipped(frame,status.str(),screen_w);frame+="\033[0m\n";
            for(int y=0;y<view_h;++y){int previous_color=-1;for(int x=0;x<view_w;++x){const int wx=camera_x+x,wy=camera_y+y;char tile[3]={' ',' ',' '};int fg=250,bg=236;bool selected=wx==selected_x&&wy==selected_y;
                    if(wx<int(world.width)&&wy<int(world.height)){const size_t ci=size_t(wy)*world.width+size_t(wx);format_tile(world,world.cells[ci],agent_at[ci],tile_scale,tile,fg,bg);}
                    const int color_key=fg*256+bg;if(selected)frame+="\033[7m";if(color_key!=previous_color){set_ansi_cell(frame,fg,bg);previous_color=color_key;}for(int col=0;col<tile_scale;++col)frame+=tile[col];if(selected)frame+="\033[27m";
                }frame+="\033[0m\n";}
            const Cell& c=world.cell(selected_x,selected_y);const uint32_t ci=uint32_t(selected_y)*world.width+uint32_t(selected_x);
            std::ostringstream cell_info;cell_info<<"Cell ("<<selected_x<<','<<selected_y<<") terrain="<<terrain_name(c.terrain)<<" nutrient="<<c.energy<<" fertility="<<unsigned(c.fertility)<<" block="<<(c.block==BlockType::Wall?"wall":c.block==BlockType::Battery?"battery":c.block==BlockType::Generator?"generator":"none")<<" stored="<<c.block_energy;
            if(c.block==BlockType::Generator)cell_info<<" generator="<<(c.generator_active?"active":"building")<<' '<<c.generator_progress<<'/'<<world.parameters.generator_build_cost;
            if(c.block_hp)cell_info<<" block_hp="<<c.block_hp;
            if(c.obstacle_hp)cell_info<<" organic_barrier_hp="<<c.obstacle_hp;
            append_clipped(frame,cell_info.str(),screen_w);frame+='\n';
            const Id selected_agent=agent_at[ci];std::string agent_info="Agent: none";
            if(selected_agent!=invalid_id){std::ostringstream details;inspect_agent(world,selected_agent,details);agent_info=details.str();for(char& ch:agent_info)if(ch=='\n')ch=' ';}
            append_wrapped(frame,agent_info,screen_w,3);
            frame+="\033[36m";std::string controls="Arrows/HJKL select  WASD pan  +/- magnify  Space/P pause  N step  [/] 1-32x  : commands  Q/ESC return";append_clipped(frame,controls,screen_w);frame+="\033[0m\n";
            frame+="\033[36m";append_clipped(frame,"@ clan color | + nutrient band | zoom3: @ clan/role, $ battery charge, G generator stage/store",screen_w);frame+="\033[0m\n";
            if(command_mode){frame+=':';frame+=command;frame+='_';append_clipped(frame,"",std::max(0,screen_w-int(command.size())-2));}
            else {frame+="\033[90m";append_clipped(frame,notice,screen_w);frame+="\033[0m";}
        }
        write(STDOUT_FILENO,frame.data(),frame.size());redraw=false;
        }

        fd_set read_set;FD_ZERO(&read_set);FD_SET(STDIN_FILENO,&read_set);timeval timeout{0,33000};const int ready=select(STDIN_FILENO+1,&read_set,nullptr,nullptr,&timeout);
        if(ready<=0||!FD_ISSET(STDIN_FILENO,&read_set))continue;
        std::array<char,64> keys{};const ssize_t received=read(STDIN_FILENO,keys.data(),keys.size());if(received<=0)continue;
        redraw=true;
        for(ssize_t i=0;i<received&&!exit_requested;++i){char key=keys[size_t(i)];
            if(page_mode){if(key==27&&i+2<received&&keys[size_t(i+1)]=='['){key=keys[size_t(i+2)];i+=2;if(key=='B'&&page_offset+1<page_lines.size())++page_offset;else if(key=='A'&&page_offset)--page_offset;continue;}if(key=='q'||key==27){page_mode=false;continue;}if(key=='j'){if(page_offset+1<page_lines.size())++page_offset;}else if(key=='k'&&page_offset)--page_offset;continue;}
            if(command_mode){if(key==27){command_mode=false;command.clear();continue;}if(key=='\r'||key=='\n'){command_mode=false;execute(command);command.clear();continue;}if(key==127||key=='\b'){if(!command.empty())command.pop_back();continue;}if(key>=32&&key<127)command+=key;continue;}
            if(key==27&&i+2<received&&keys[size_t(i+1)]=='['){key=keys[size_t(i+2)];i+=2;if(key=='A')key='k';else if(key=='B')key='j';else if(key=='C')key='l';else if(key=='D')key='h';else continue;}
            if(key=='q'||key==27){exit_requested=1;break;}
            if(key==':'||key=='/'){command_mode=true;command.clear();continue;}
            if(key==' '||key=='p'||key=='P'){paused=!paused;run_remaining=0;continue;}
            if(key=='n'||key=='N'){paused=true;run_remaining=0;step_requested=true;continue;}
            if(key=='+'||key=='='){tile_scale=std::min(3,tile_scale+1);continue;}
            if(key=='-'){tile_scale=std::max(1,tile_scale-1);continue;}
            if(key=='['){speed_index=std::max(0,speed_index-1);continue;}if(key==']'){speed_index=std::min(5,speed_index+1);continue;}
            if(key=='w'||key=='W'){camera_y-=2;continue;}if(key=='s'||key=='S'){camera_y+=2;continue;}if(key=='a'||key=='A'){camera_x-=2;continue;}if(key=='d'||key=='D'){camera_x+=2;continue;}
            if(key=='h'||key=='H')--selected_x;else if(key=='l'||key=='L')++selected_x;else if(key=='k'||key=='K')--selected_y;else if(key=='j'||key=='J')++selected_y;
        }
    }
}
} // namespace sim
