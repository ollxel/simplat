// Micro-benchmark for the world grid refactor (not registered as a ctest).
// Reports initialization cost, steady-state tick cost, and snapshot size so the
// before/after numbers in the perf report are reproducible.
#include "sim/engine.hpp"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>

namespace {
using clock_type=std::chrono::steady_clock;
double ms_since(clock_type::time_point start) {
    return std::chrono::duration<double,std::milli>(clock_type::now()-start).count();
}
void run(const char* label,uint32_t agents,uint32_t ticks) {
    sim::World world;
    const auto init_start=clock_type::now();
    world.initialize(42,agents,128,48);
    const double init_ms=ms_since(init_start);
    const auto tick_start=clock_type::now();
    world.step(ticks);
    const double total_ms=ms_since(tick_start);
    std::printf("%-8s agents=%-5u ticks=%-5u init=%.3fms tick_total=%.3fms per_tick=%.6fms\n",
        label,agents,ticks,init_ms,total_ms,total_ms/double(ticks));
}
}

int main() {
    run("empty",0,2000);
    run("loaded",1000,500);
    sim::World world; world.initialize(42,0,128,48); world.step(50);
    const auto path=std::filesystem::temp_directory_path()/"simplat-bench.snapshot";
    std::string error;
    const auto save_start=clock_type::now();
    if(!world.save(path,error)) { std::fprintf(stderr,"save failed: %s\n",error.c_str()); return 1; }
    const double save_ms=ms_since(save_start);
    const auto size=std::filesystem::file_size(path);
    const auto load_start=clock_type::now();
    sim::World restored; restored.initialize(1,1);
    if(!restored.load(path,error)) { std::fprintf(stderr,"load failed: %s\n",error.c_str()); return 1; }
    const double load_ms=ms_since(load_start);
    std::printf("snapshot bytes=%llu save=%.3fms load=%.3fms hash_stable=%d\n",
        (unsigned long long)size,save_ms,load_ms,restored.state_hash()==world.state_hash());
    std::filesystem::remove(path);
    return 0;
}
