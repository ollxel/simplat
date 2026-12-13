#pragma once
#include <cstdint>
#include <string_view>

namespace sim {
// This server binds only to IPv4 loopback. Accept only the two loopback
// authorities that a browser may use to reach its own observatory instance.
bool web_request_origin_allowed(std::string_view host,std::string_view origin,
                                uint16_t port,bool require_origin);
// Parse a decimal tick budget without accepting signs, suffixes or overflow.
// A false result means the request must be rejected before stepping the world.
bool web_parse_tick_budget(std::string_view text,uint32_t default_value,
                           uint32_t maximum,uint32_t& result) noexcept;
}
