#include "sim/engine.hpp"
#include <chrono>
#include <cstdio>
int main(){
  using clock=std::chrono::steady_clock;
  sim::World a,b;const auto begin=clock::now();a.initialize(42,5000,256,256);const auto init=clock::now();
  a.step(2000);const auto end=clock::now();b.initialize(42,5000,256,256);b.step(2000);
  const bool deterministic=a.state_hash()==b.state_hash();
  const double init_ms=std::chrono::duration<double,std::milli>(init-begin).count();
  const double total_ms=std::chrono::duration<double,std::milli>(end-init).count();
  std::printf("benchmark agents=5000 ticks=2000 init_ms=%.2f total_ms=%.2f ms_per_tick=%.4f hash=%llu deterministic=%s living=%zu\n",init_ms,total_ms,total_ms/2000.0,(unsigned long long)a.state_hash(),deterministic?"yes":"no",a.living_count());
  return deterministic?0:1;
}
