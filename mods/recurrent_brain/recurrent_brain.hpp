#pragma once
#include "sim/engine.hpp"
#include <array>
#include <cstdint>
#include <iosfwd>
#include <string_view>
#include <vector>

namespace sim::brain {
inline constexpr size_t input_count = 28;
inline constexpr size_t hidden_count = 8;
inline constexpr size_t output_count = 8;
inline constexpr size_t connection_count = input_count*hidden_count + hidden_count*hidden_count + hidden_count*output_count;

enum class BrainMode : uint8_t { Evolved, ZeroOutput, RandomWeights };
struct Rng {
  uint64_t state{};
  uint64_t next() noexcept;
  float uniform() noexcept;
};
struct RecurrentBrain {
  std::array<float,input_count*hidden_count> input_weights{};
  std::array<float,hidden_count*hidden_count> recurrent_weights{};
  std::array<float,hidden_count*output_count> output_weights{};
  std::array<float,hidden_count> hidden_bias{};
  std::array<float,output_count> output_bias{};
  std::array<float,hidden_count> state{};
  std::array<uint8_t,connection_count> enabled{};
  uint16_t compute_remainder{};
  uint16_t active_connections() const noexcept;
  uint64_t hash() const noexcept;
};

class RecurrentBrainMod final : public Mod {
public:
  explicit RecurrentBrainMod(BrainMode mode=BrainMode::Evolved) noexcept : mode_(mode) {}
  std::string_view name() const noexcept override { return "sim.recurrent_brain"; }
  bool supplies_intents() const noexcept override { return true; }
  void on_attach(World& world,uint32_t count) override;
  void on_tick(World& world,uint64_t tick) override;
  bool on_agent_tick(World& world,uint32_t agent,const AgentView& view,ActionIntent& intent) override;
  void on_action_result(World& world,uint32_t agent,uint32_t action,bool succeeded) override;
  int32_t metabolic_cost(World& world,uint32_t agent) override;
  void on_birth(World& world,uint32_t child,uint32_t parent_a,uint32_t parent_b) override;
  void on_death(World& world,uint32_t agent) override;
  void inspect_agent(const World& world,uint32_t agent,std::ostream& out) const override;
  void log_summary(std::ostream& out) const override;
  void write_web_snapshot(const World& world,std::ostream& out) const override;
  void write_web_agent_json(const World& world,uint32_t agent,std::ostream& out) const override;
  uint64_t state_hash() const noexcept override;
  void save_state(std::ostream& out) const override;
  bool load_state(std::istream& in) override;

  const RecurrentBrain& brain(uint32_t agent) const { return brains_.at(agent); }
  BrainMode mode() const noexcept { return mode_; }
private:
  static float gaussian(Rng& rng) noexcept;
  static void initialize_brain(RecurrentBrain& brain,Rng& rng) noexcept;
  static void mutate_brain(RecurrentBrain& brain,Rng& rng) noexcept;
  static const char* action_name(uint8_t action) noexcept;
  static void evaluate(RecurrentBrain& brain,const float* input,float* output) noexcept;

  BrainMode mode_{BrainMode::Evolved};
  std::vector<RecurrentBrain> brains_;
  std::vector<uint8_t> live_,last_action_,last_success_;
  std::array<uint64_t,output_count> action_counts_{};
  uint64_t births_{},deaths_{},successful_actions_{},failed_actions_{};
};
} // namespace sim::brain
