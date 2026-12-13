#include "sim/web_security.hpp"
#include <cstdio>

int main(){
  int failures=0;
  auto check=[&](bool ok,const char* text){if(!ok){std::fprintf(stderr,"FAIL: %s\n",text);++failures;}};
  check(sim::web_request_origin_allowed("127.0.0.1:8765","http://127.0.0.1:8765",8765,true),"same-origin loopback host is accepted");
  check(sim::web_request_origin_allowed("localhost:8765","http://localhost:8765",8765,true),"localhost alias is accepted");
  check(sim::web_request_origin_allowed("127.0.0.1:8765","",8765,false),"same-origin GET without Origin is accepted");
  check(!sim::web_request_origin_allowed("example.com:8765","http://example.com:8765",8765,true),"external Host is rejected");
  check(!sim::web_request_origin_allowed("127.0.0.1:8765","http://evil.example",8765,true),"external Origin is rejected");
  check(!sim::web_request_origin_allowed("127.0.0.1:8765","",8765,true),"state-changing request without Origin is rejected");
  check(!sim::web_request_origin_allowed("127.0.0.1:9999","http://127.0.0.1:9999",8765,true),"authority on a different port is rejected");
  check(!sim::web_request_origin_allowed("127.0.0.1","http://127.0.0.1",8765,true),"implicit Host port is rejected");
  check(!sim::web_request_origin_allowed("127.0.0.1:8765","http://localhost:8765",8765,true),"Origin must match the exact Host authority");
  check(!sim::web_request_origin_allowed("127.0.0.1:8765","https://127.0.0.1:8765",8765,true),"HTTPS Origin is not accepted by the HTTP-only loopback server");
  check(!sim::web_request_origin_allowed("127.0.0.1:8765","http://127.0.0.1:8765.evil",8765,true),"look-alike Origin suffix is rejected");
  uint32_t ticks=999;
  check(sim::web_parse_tick_budget("32",1,32,ticks)&&ticks==32,"maximum tick budget is accepted");
  check(sim::web_parse_tick_budget("",16,32,ticks)&&ticks==16,"default run budget is applied");
  check(!sim::web_parse_tick_budget("33",16,32,ticks),"over-budget requests are rejected");
  check(!sim::web_parse_tick_budget("-1",16,32,ticks),"negative tick counts are rejected");
  check(!sim::web_parse_tick_budget("16ticks",16,32,ticks),"non-decimal tick arguments are rejected");
  check(!sim::web_parse_tick_budget("4294967296",16,32,ticks),"overflowing tick arguments are rejected");
  return failures?1:0;
}
