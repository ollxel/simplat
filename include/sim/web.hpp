#pragma once
#include <cstdint>

namespace sim {
class World;
// Runs a single-threaded loopback HTTP server; the same World remains the only
// simulation state and is advanced on the server event loop.
int run_web(World& world, uint16_t port = 8765);
}
