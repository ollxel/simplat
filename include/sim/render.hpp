#pragma once
#include "sim/engine.hpp"
#include <iosfwd>
#include <string_view>
namespace sim {
void render_map(const World&, std::ostream&);
void render_status(const World&, std::ostream&);
void render_chronicle(const World&, std::ostream&, size_t limit = 20, std::string_view filter = {});
void render_story(const World&, std::ostream&, size_t limit = 20);
void inspect_agent(const World&, Id, std::ostream&);
void render_factions(const World&, std::ostream&);
}
