#include "sim/web.hpp"
#include "sim/web_security.hpp"
#include "sim/engine.hpp"
#include "sim/render.hpp"
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cctype>
#include <charconv>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>

namespace sim {
namespace {
volatile std::sig_atomic_t web_stop_requested=0;
void request_web_stop(int){web_stop_requested=1;}
class SignalScope {
public:
 SignalScope(){struct sigaction a{};a.sa_handler=request_web_stop;sigemptyset(&a.sa_mask);a.sa_flags=0;sigaction(SIGINT,&a,&old_int_);sigaction(SIGTERM,&a,&old_term_);sigaction(SIGHUP,&a,&old_hup_);web_stop_requested=0;}
 ~SignalScope(){sigaction(SIGINT,&old_int_,nullptr);sigaction(SIGTERM,&old_term_,nullptr);sigaction(SIGHUP,&old_hup_,nullptr);}
private:struct sigaction old_int_{},old_term_{},old_hup_{};
};
struct Request{std::string method,path,body,host,origin;};
bool read_request(int fd,Request& r){
 constexpr size_t max_header=16384,max_body=8192;
 std::string bytes;bytes.reserve(4096);std::array<char,4096> buffer{};
 size_t header_end=std::string::npos,expected=0;bool saw_length=false,saw_host=false,saw_origin=false;
 while(header_end==std::string::npos){
   if(bytes.size()>=max_header)return false;
   const size_t room=std::min(buffer.size(),max_header-bytes.size());
   const ssize_t got=recv(fd,buffer.data(),room,0);
   if(got<0){if(errno==EINTR)continue;return false;}if(!got)return false;
   bytes.append(buffer.data(),size_t(got));header_end=bytes.find("\r\n\r\n");
 }
 if(header_end+4>max_header)return false;
 const size_t first_end=bytes.find("\r\n");if(first_end==std::string::npos||first_end>2048)return false;
 std::istringstream first(bytes.substr(0,first_end));std::string method,target,version,extra;
 if(!(first>>method>>target>>version)||(first>>extra)||version!="HTTP/1.1"||target.empty()||target.front()!='/'||target.size()>2048)return false;
 if(method!="GET"&&method!="POST")return false;
 r.method=std::move(method);r.path=std::move(target);
 const std::string headers=bytes.substr(first_end+2,header_end-(first_end+2));size_t cursor=0;
 while(cursor<headers.size()){
   const size_t line_end=headers.find("\r\n",cursor);const size_t end=line_end==std::string::npos?headers.size():line_end;
   const std::string_view row(headers.data()+cursor,end-cursor);if(row.empty())break;
   const size_t colon=row.find(':');if(colon==std::string_view::npos||colon==0)return false;
   std::string key(row.substr(0,colon));std::transform(key.begin(),key.end(),key.begin(),[](unsigned char c){return char(std::tolower(c));});
   std::string_view value=row.substr(colon+1);
   while(!value.empty()&&(value.front()==' '||value.front()=='\t'))value.remove_prefix(1);
   while(!value.empty()&&(value.back()==' '||value.back()=='\t'))value.remove_suffix(1);
   if(key=="content-length"){
     if(saw_length||value.empty())return false;saw_length=true;
     size_t parsed=0;for(char c:value){if(c<'0'||c>'9')return false;const size_t digit=size_t(c-'0');if(parsed>(max_body-digit)/10)return false;parsed=parsed*10+digit;}
     if(parsed>max_body)return false;expected=parsed;
   }else if(key=="host"){
     if(saw_host||value.empty()||value.size()>255)return false;saw_host=true;r.host.assign(value);
   }else if(key=="origin"){
     if(saw_origin||value.empty()||value.size()>512)return false;saw_origin=true;r.origin.assign(value);
   }else if(key=="transfer-encoding"||key=="expect")return false;
   cursor=line_end==std::string::npos?headers.size():line_end+2;
 }
 if(method=="POST"&&!saw_length)return false;
 const size_t body_start=header_end+4,body_end=body_start+expected;
 if(bytes.size()>body_end)return false; // no pipelined or ambiguous trailing request bytes
 while(bytes.size()<body_end){
   const size_t room=std::min(buffer.size(),body_end-bytes.size());
   const ssize_t got=recv(fd,buffer.data(),room,0);
   if(got<0){if(errno==EINTR)continue;return false;}if(!got)return false;
   bytes.append(buffer.data(),size_t(got));
 }
 r.body.assign(bytes.data()+body_start,expected);return true;
}

bool send_all(int fd,std::string_view bytes){size_t sent=0;while(sent<bytes.size()){
#if defined(MSG_NOSIGNAL)
 const ssize_t n=send(fd,bytes.data()+sent,bytes.size()-sent,MSG_NOSIGNAL);
#else
 const ssize_t n=send(fd,bytes.data()+sent,bytes.size()-sent,0);
#endif
 if(n<0){if(errno==EINTR)continue;return false;}if(!n)return false;sent+=size_t(n);}return true;}
std::string json_escape(std::string_view s){std::string out;out.reserve(s.size()+8);for(unsigned char c:s)switch(c){case '"':out+="\\\"";break;case '\\':out+="\\\\";break;case '\n':out+="\\n";break;case '\r':out+="\\r";break;case '\t':out+="\\t";break;default:if(c>=0x20)out+=char(c);break;}return out;}
void append_u16(std::string&o,uint16_t v){o.push_back(char(v&255));o.push_back(char(v>>8));}
void append_u32(std::string&o,uint32_t v){for(int i=0;i<4;++i)o.push_back(char(v>>(i*8)));}
void append_u64(std::string&o,uint64_t v){for(int i=0;i<8;++i)o.push_back(char(v>>(i*8)));}
// SPF1: 24-byte header, 8 bytes per cell, 22 bytes per living agent.
void write_frame(const World&w,bool playing,uint32_t speed,std::string&out){out.clear();out.reserve(24+w.cells.size()*8+w.living_count()*22);out.append("SPF1",4);append_u16(out,w.width);append_u16(out,w.height);append_u64(out,w.tick);append_u32(out,uint32_t(w.living_count()));append_u16(out,uint16_t(speed));append_u16(out,playing?1u:0u);
 for(const Cell&c:w.cells){out.push_back(char(c.terrain));out.push_back(char(c.fertility));out.push_back(char(c.block));out.push_back(char(uint8_t((c.obstacle_hp?1:0)|(c.generator_active?2:0))));append_u16(out,uint16_t(std::min<uint32_t>(c.energy,UINT16_MAX)));append_u16(out,uint16_t(std::min<uint32_t>(c.block_energy,UINT16_MAX)));}
 for(Id id=0;id<w.alive.size();++id)if(w.alive[id]){append_u32(out,id);append_u16(out,uint16_t(w.pos_x[id]));append_u16(out,uint16_t(w.pos_y[id]));append_u16(out,uint16_t(std::clamp(w.energy[id],0,int32_t(UINT16_MAX))));append_u16(out,uint16_t(std::clamp(w.max_energy[id],0,int32_t(UINT16_MAX))));append_u16(out,uint16_t(std::clamp(w.hp[id],0,int32_t(UINT16_MAX))));append_u16(out,uint16_t(std::clamp(w.max_hp[id],0,int32_t(UINT16_MAX))));append_u32(out,w.clan_id[id]);append_u16(out,uint16_t(std::clamp(w.strength[id],0,int32_t(UINT16_MAX))));}}
std::string field_string(std::string_view body,std::string_view field){const std::string key="\""+std::string(field)+"\"";size_t p=body.find(key);if(p==std::string_view::npos)return {};p=body.find(':',p+key.size());if(p==std::string_view::npos)return {};p=body.find('"',p+1);if(p==std::string_view::npos)return {};const size_t e=body.find('"',p+1);return e==std::string_view::npos?std::string{}:std::string(body.substr(p+1,e-p-1));}
uint32_t field_number(std::string_view body,std::string_view field,uint32_t fallback){const std::string key="\""+std::string(field)+"\"";size_t p=body.find(key);if(p==std::string_view::npos)return fallback;p=body.find(':',p+key.size());if(p==std::string_view::npos)return fallback;const std::string tail(body.substr(p+1));char* e=nullptr;const unsigned long v=std::strtoul(tail.c_str(),&e,10);return e==tail.c_str()?fallback:uint32_t(std::min<unsigned long>(v,UINT32_MAX));}
uint32_t query_number(std::string_view path,std::string_view key,uint32_t fallback){const std::string needle=std::string(key)+"=";size_t p=path.find(needle);if(p==std::string_view::npos)return fallback;const std::string tail(path.substr(p+needle.size()));char*e=nullptr;const unsigned long v=std::strtoul(tail.c_str(),&e,10);return e==tail.c_str()?fallback:uint32_t(std::min<unsigned long>(v,UINT32_MAX));}
void respond(int fd,int status,std::string_view reason,std::string_view type,std::string_view body){std::ostringstream h;h<<"HTTP/1.1 "<<status<<' '<<reason<<"\r\nContent-Type: "<<type<<"\r\nContent-Length: "<<body.size()<<"\r\nCache-Control: no-store\r\nConnection: close\r\nX-Content-Type-Options: nosniff\r\n\r\n";send_all(fd,h.str());send_all(fd,body);}
std::string mime(const std::filesystem::path&p){const std::string e=p.extension().string();if(e==".html")return "text/html; charset=utf-8";if(e==".js"||e==".mjs")return "text/javascript; charset=utf-8";if(e==".css")return "text/css; charset=utf-8";if(e==".svg")return "image/svg+xml";if(e==".png")return "image/png";if(e==".ico")return "image/x-icon";if(e==".woff2")return "font/woff2";return "application/octet-stream";}
bool serve_static(int fd,std::string_view route){
#ifdef SIMPLAT_WEB_DIR
 std::string relative=route=="/"?"index.html":std::string(route.substr(1));if(relative.find("..")!=std::string::npos||relative.find('\\')!=std::string::npos){respond(fd,400,"Bad Request","text/plain","bad path");return true;}
 const std::filesystem::path path=std::filesystem::path(SIMPLAT_WEB_DIR)/relative;std::ifstream f(path,std::ios::binary);if(!f)return false;std::ostringstream data;data<<f.rdbuf();const std::string body=data.str();respond(fd,200,"OK",mime(path),body);return true;
#else
 (void)fd;(void)route;return false;
#endif
}
void execute_command(int fd,World&w,std::string_view command,bool&playing){while(!command.empty()&&command.front()==' ')command.remove_prefix(1);const size_t split=command.find(' ');const std::string_view op=command.substr(0,split);std::string_view arg=split==command.npos?std::string_view{}:command.substr(split+1);while(!arg.empty()&&arg.front()==' ')arg.remove_prefix(1);std::ostringstream out;bool ok=true;
 if(op=="pause"){playing=false;out<<"Paused.";}else if(op=="resume"||op=="play"){playing=true;out<<"Running.";}
 else if(op=="step"){uint32_t n=1;if(!web_parse_tick_budget(arg,1,32,n)){ok=false;out<<"step requires a decimal tick count from 0 to 32";}else{w.step(n);playing=false;out<<"Advanced "<<n<<" ticks.";}}
 else if(op=="run"){uint32_t n=16;if(!web_parse_tick_budget(arg,16,32,n)){ok=false;out<<"run requires a decimal tick count from 0 to 32";}else{w.step(n);out<<"Ran "<<n<<" ticks.";}}
 else if(op=="status")render_status(w,out);else if(op=="map")render_map(w,out);
 else if(op=="story"){const size_t n=arg.empty()?10u:size_t(std::strtoul(std::string(arg).c_str(),nullptr,10));render_story(w,out,std::min<size_t>(n,100));}
 else if(op=="log"){const size_t n=arg.empty()?20u:size_t(std::strtoul(std::string(arg).c_str(),nullptr,10));render_chronicle(w,out,std::min<size_t>(n,1000));}
 else if(op=="brain")w.log_mods(out);else if(op=="inspect"){const uint32_t id=uint32_t(std::strtoul(std::string(arg).c_str(),nullptr,10));inspect_agent(w,id,out);}
 else if(op=="save"||op=="load"){ok=false;out<<"save/load through /api/command is disabled; use the fixed snapshot controls";}
 else if(op=="quit"||op=="q"){web_stop_requested=1;out<<"Stopping Web Observatory.";}else{ok=false;out<<"Unknown command. Try :help.";}
 const std::string msg=out.str();const std::string body=std::string("{\"ok\":")+(ok?"true":"false")+",\"message\":\""+json_escape(msg)+"\",\"tick\":"+std::to_string(w.tick)+"}";respond(fd,ok?200:400,ok?"OK":"Bad Request","application/json; charset=utf-8",body);
}
void handle_client(int client,World&w,bool&playing,uint32_t&speed,uint16_t port){
#if defined(SO_NOSIGPIPE)
 int no_sigpipe=1;setsockopt(client,SOL_SOCKET,SO_NOSIGPIPE,&no_sigpipe,sizeof(no_sigpipe));
#endif
 timeval timeout{1,0};setsockopt(client,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));setsockopt(client,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof(timeout));Request r;if(!read_request(client,r)){respond(client,400,"Bad Request","text/plain","bad request");return;}
 const bool requires_origin=r.method=="POST";
 if(!web_request_origin_allowed(r.host,r.origin,port,requires_origin)){respond(client,403,"Forbidden","text/plain","host/origin rejected");return;}
 const size_t query=r.path.find('?');const std::string route=r.path.substr(0,query);
 if(r.method=="GET"&&route=="/favicon.ico"){respond(client,204,"No Content","image/x-icon","");return;}
 if(r.method=="GET"&&route=="/api/frame"){std::string frame;write_frame(w,playing,speed,frame);respond(client,200,"OK","application/octet-stream",frame);return;}
 if(r.method=="GET"&&route=="/api/inspect"){const uint32_t id=query_number(r.path,"id",invalid_id);if(id>=w.agent_capacity()){respond(client,404,"Not Found","application/json","{\"error\":\"agent id out of range\"}");return;}
  std::ostringstream o;o.imbue(std::locale::classic());o<<"{\"id\":"<<id<<",\"alive\":"<<(w.alive[id]?"true":"false")<<",\"x\":"<<w.pos_x[id]<<",\"y\":"<<w.pos_y[id]<<",\"energy\":"<<w.energy[id]<<",\"max_energy\":"<<w.max_energy[id]<<",\"hp\":"<<w.hp[id]<<",\"max_hp\":"<<w.max_hp[id]<<",\"strength\":"<<w.strength[id]<<",\"clan\":"<<w.clan_id[id]<<",\"gestation\":"<<w.gestation_timer[id]<<",\"build_cooldown\":"<<w.build_cooldown[id]<<",\"birth_cooldown\":"<<w.birth_cooldown[id]<<",\"tick\":"<<w.tick<<",\"brain\":";w.write_web_agent_json(id,o);o<<'}';const std::string body=o.str();respond(client,200,"OK","application/json; charset=utf-8",body);return;}
 if(r.method=="POST"&&route=="/api/control"){const std::string action=field_string(r.body,"action");std::string message;bool ok=true;
  if(action=="play"){playing=true;message="simulation running";}else if(action=="pause"){playing=false;message="simulation paused";}else if(action=="step"){w.step(1);playing=false;message="advanced one tick";}else if(action=="speed"){speed=std::clamp(field_number(r.body,"value",speed),1u,32u);message="speed updated";}
  else if(action=="save"||action=="load"){std::string error;ok=action=="save"?w.save("simplat-web.snapshot",error):w.load("simplat-web.snapshot",error);message=ok?(action=="save"?"saved simplat-web.snapshot":"loaded simplat-web.snapshot"):error;}else{ok=false;message="unknown action";}
  const std::string body=std::string("{\"ok\":")+(ok?"true":"false")+",\"message\":\""+json_escape(message)+"\",\"tick\":"+std::to_string(w.tick)+"}";respond(client,ok?200:400,ok?"OK":"Bad Request","application/json; charset=utf-8",body);return;}
 if(r.method=="POST"&&route=="/api/command"){execute_command(client,w,field_string(r.body,"command"),playing);return;}
 if(r.method=="GET"&&route.rfind("/api/",0)==0){respond(client,404,"Not Found","application/json","{\"error\":\"unknown api endpoint\"}");return;}
 if(r.method=="GET"&&serve_static(client,route))return;respond(client,404,"Not Found","text/plain","not found");
}
} // namespace
int run_web(World&w,uint16_t port){const int server=socket(AF_INET,SOCK_STREAM,0);if(server<0){std::cerr<<"web: socket failed: "<<std::strerror(errno)<<'\n';return 2;}int reuse=1;setsockopt(server,SOL_SOCKET,SO_REUSEADDR,&reuse,sizeof(reuse));sockaddr_in address{};address.sin_family=AF_INET;address.sin_port=htons(port);address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
 if(bind(server,reinterpret_cast<sockaddr*>(&address),sizeof(address))<0){std::cerr<<"web: cannot bind 127.0.0.1:"<<port<<": "<<std::strerror(errno)<<'\n';close(server);return 2;}if(listen(server,32)<0){std::cerr<<"web: listen failed: "<<std::strerror(errno)<<'\n';close(server);return 2;}
 SignalScope signals;bool playing=true;uint32_t speed=1;using Clock=std::chrono::steady_clock;auto next_tick=Clock::now();std::cout<<"simplat Web UI: http://127.0.0.1:"<<port<<"/  (Ctrl-C to stop)\n"<<std::flush;
 while(!web_stop_requested){const auto now=Clock::now();if(playing&&now>=next_tick){w.step(speed);next_tick=now+std::chrono::milliseconds(25);}fd_set read_set;FD_ZERO(&read_set);FD_SET(server,&read_set);timeval wait{0,5000};const int ready=select(server+1,&read_set,nullptr,nullptr,&wait);if(ready<0){if(errno==EINTR)continue;std::cerr<<"web: select failed: "<<std::strerror(errno)<<'\n';break;}if(ready>0&&FD_ISSET(server,&read_set)){const int client=accept(server,nullptr,nullptr);if(client>=0){handle_client(client,w,playing,speed,port);close(client);}}}
 close(server);std::cout<<"simplat Web UI stopped at tick "<<w.tick<<'\n';return 0;}
} // namespace sim
