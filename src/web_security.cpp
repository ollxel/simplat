#include "sim/web_security.hpp"
#include <charconv>
#include <string>

namespace sim {
namespace {
bool equal_ascii_ci(std::string_view a,std::string_view b) noexcept {
  if(a.size()!=b.size())return false;
  for(size_t i=0;i<a.size();++i){char x=a[i],y=b[i];if(x>='A'&&x<='Z')x=char(x-'A'+'a');if(y>='A'&&y<='Z')y=char(y-'A'+'a');if(x!=y)return false;}
  return true;
}
}
bool web_request_origin_allowed(std::string_view host,std::string_view origin,uint16_t port,bool require_origin) {
  const std::string suffix=":"+std::to_string(port);
  const bool host_ip=equal_ascii_ci(host,std::string("127.0.0.1")+suffix);
  const bool host_local=equal_ascii_ci(host,std::string("localhost")+suffix);
  if(!host_ip&&!host_local)return false;
  if(origin.empty())return !require_origin;
  constexpr std::string_view scheme="http://";
  if(origin.size()<=scheme.size()||!equal_ascii_ci(origin.substr(0,scheme.size()),scheme))return false;
  // Origin and Host must name the same loopback authority, not merely two
  // individually trusted aliases. Non-default ports and HTTPS are rejected.
  const std::string_view authority=origin.substr(scheme.size());
  return host_ip?equal_ascii_ci(authority,std::string("127.0.0.1")+suffix)
                :equal_ascii_ci(authority,std::string("localhost")+suffix);
}

bool web_parse_tick_budget(std::string_view text,uint32_t default_value,uint32_t maximum,uint32_t& result) noexcept {
  if(text.empty()){result=default_value;return default_value<=maximum;}
  uint32_t parsed=0;const auto conversion=std::from_chars(text.data(),text.data()+text.size(),parsed,10);
  if(conversion.ec!=std::errc{}||conversion.ptr!=text.data()+text.size()||parsed>maximum)return false;
  result=parsed;return true;
}
} // namespace sim
