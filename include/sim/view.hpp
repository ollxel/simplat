#pragma once
#include "sim/engine.hpp"
namespace sim {
// Interactive ANSI terminal view. Controls: space pause/resume, n step, +/- speed, q quit.
void run_view(World& world);
}
