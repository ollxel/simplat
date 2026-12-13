#include "recurrent_brain.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <iomanip>
#include <istream>
#include <limits>
#include <ostream>

namespace sim::brain {
namespace {
constexpr float active_threshold=0.15f;
constexpr float two_pi=6.2831853071795864769f;
constexpr float mutation_sigma=0.35f;
constexpr float mutation_probability=0.10f;
constexpr uint32_t milli_energy_per_connection=2;
uint64_t seed_for(uint64_t seed,uint32_t id) noexcept {
  return mix64(seed ^ (uint64_t(id)+1u)*0xd1b54a32d192ed03ULL ^ 0x726563757272656eULL);
}
bool connection_active(const RecurrentBrain& b,size_t i,float weight) noexcept {
  return b.enabled[i] && std::abs(weight)>=active_threshold;
}
}

uint64_t Rng::next() noexcept {
  state+=0x9e3779b97f4a7c15ULL;
  uint64_t z=state;z=(z^(z>>30))*0xbf58476d1ce4e5b9ULL;z=(z^(z>>27))*0x94d049bb133111ebULL;return z^(z>>31);
}
float Rng::uniform() noexcept { return float(next()>>40)*(1.0f/16777216.0f); }

float RecurrentBrainMod::gaussian(Rng& rng) noexcept {
  // Box–Muller gives a real N(0,1) mutation with explicit, reproducible RNG
  // state rather than implementation-defined std::normal_distribution state.
  const float u1=std::max(rng.uniform(),1.0f/16777216.0f);
  const float u2=rng.uniform();
  return std::sqrt(-2.f*std::log(u1))*std::cos(two_pi*u2);
}
void RecurrentBrainMod::initialize_brain(RecurrentBrain& b,Rng& rng) noexcept {
  for(float& w:b.input_weights)w=gaussian(rng)*0.20f;
  for(float& w:b.recurrent_weights)w=gaussian(rng)*0.075f;
  for(float& w:b.output_weights)w=gaussian(rng)*0.22f;
  for(float& bias:b.hidden_bias)bias=gaussian(rng)*0.03f;
  for(float& bias:b.output_bias)bias=gaussian(rng)*0.03f;

  b.state.fill(0.f);b.enabled.fill(1);b.compute_remainder=0;
}
void RecurrentBrainMod::mutate_brain(RecurrentBrain& b,Rng& rng) noexcept {
  auto mutate_weights=[&](auto& weights,float scale){for(float& w:weights)if(rng.uniform()<mutation_probability)w=std::clamp(w+gaussian(rng)*mutation_sigma*scale,-2.5f,2.5f);};
  mutate_weights(b.input_weights,1.f);
  mutate_weights(b.recurrent_weights,0.65f);
  mutate_weights(b.output_weights,1.f);
  mutate_weights(b.hidden_bias,0.5f);
  mutate_weights(b.output_bias,0.5f);
  for(uint8_t& enabled:b.enabled)if((rng.next()&4095u)==0u)enabled^=1u;
  b.state.fill(0.f);b.compute_remainder=0;
}

uint16_t RecurrentBrain::active_connections() const noexcept {
  uint16_t count=0;size_t k=0;
  for(float w:input_weights)count+=connection_active(*this,k++,w);
  for(float w:recurrent_weights)count+=connection_active(*this,k++,w);
  for(float w:output_weights)count+=connection_active(*this,k++,w);
  return count;
}
uint64_t RecurrentBrain::hash() const noexcept {
  uint64_t h=0x726563757272656eULL;size_t i=0;
  auto add=[&](float v){h=mix64(h^std::bit_cast<uint32_t>(v)^uint64_t(i++<<1));};
  for(float v:input_weights)add(v);for(float v:recurrent_weights)add(v);for(float v:output_weights)add(v);
  for(float v:hidden_bias)add(v);for(float v:output_bias)add(v);for(float v:state)add(v);
  for(uint8_t v:enabled)h=mix64(h^v^uint64_t(i++<<1));return mix64(h^compute_remainder);
}
void RecurrentBrainMod::evaluate(RecurrentBrain& b,const float* input,float* output) noexcept {
  std::array<float,hidden_count> next{};
  size_t edge=0;
  for(size_t h=0;h<hidden_count;++h){float sum=b.hidden_bias[h];
    for(size_t i=0;i<input_count;++i){const float w=b.input_weights[h*input_count+i];if(connection_active(b,edge,w))sum+=input[i]*w;++edge;}
    for(size_t j=0;j<hidden_count;++j){const float w=b.recurrent_weights[h*hidden_count+j];if(connection_active(b,edge,w))sum+=b.state[j]*w;++edge;}
    next[h]=std::tanh(sum);
  }
  b.state=next;
  std::array<float,output_count> sums=b.output_bias;
  // Keep the traversal order identical to RecurrentBrain::active_connections()
  // so the connection mask and its energy price refer to the same edges.
  for(size_t h=0;h<hidden_count;++h)for(size_t a=0;a<output_count;++a){
    const size_t index=h*output_count+a;const float w=b.output_weights[index];
    if(connection_active(b,edge,w))sums[a]+=next[h]*w;
    ++edge;
  }
  for(size_t a=0;a<output_count;++a)output[a]=std::tanh(sums[a]);
}
const char* RecurrentBrainMod::action_name(uint8_t a) noexcept {
  static constexpr const char* names[output_count]={"move_n","move_e","move_s","move_w","harvest","attack","share","idle"};
  return a<output_count?names[a]:"unknown";
}
void RecurrentBrainMod::on_attach(World& world,uint32_t) {
  brains_.resize(world.agent_capacity());live_.assign(world.agent_capacity(),0);last_action_.assign(world.agent_capacity(),uint8_t(output_count-1));last_success_.assign(world.agent_capacity(),0);
  for(uint32_t id=0;id<live_.size();++id)live_[id]=uint8_t(world.alive[id]!=0);
  action_counts_.fill(0);births_=deaths_=successful_actions_=failed_actions_=0;
  for(uint32_t id=0;id<brains_.size();++id){Rng rng{seed_for(world.weight_seed,id)};initialize_brain(brains_[id],rng);if(mode_==BrainMode::ZeroOutput){brains_[id]=RecurrentBrain{};}}
}
void RecurrentBrainMod::on_tick(World&,uint64_t) {}

bool RecurrentBrainMod::on_agent_tick(World& world,uint32_t id,const AgentView& view,ActionIntent& intent) {
  if(id>=brains_.size()||!world.alive[id])return false;
  std::array<float,input_count> input{};const Cell& here=world.cell(view.x,view.y);
  input[0]=std::clamp(float(view.energy)/float(std::max(1,view.max_energy)),0.f,1.f);
  input[1]=std::clamp(float(view.hp)/float(std::max(1,view.max_hp)),0.f,1.f);
  input[2]=float(view.fertility)/3.f;input[3]=std::clamp(float(here.energy)/800.f,0.f,1.f);
  static constexpr int8_t dx[4]={0,1,0,-1},dy[4]={-1,0,1,0};
  for(size_t d=0;d<4;++d){const int x=view.x+dx[d],y=view.y+dy[d];if(!world.inside(x,y))continue;const Cell& c=world.cell(x,y);const uint32_t ci=uint32_t(y)*world.width+uint32_t(x);
    input[4+d]=std::clamp(float(c.energy)/800.f,0.f,1.f);
    input[8+d]=(c.terrain!=Terrain::Water&&!c.obstacle_hp&&c.block!=BlockType::Wall&&!world.cell_occupied(ci))?1.f:0.f;
    input[12+d]=world.cell_occupied(ci)?1.f:0.f;
  }
  input[16]=std::clamp(float(world.gestation_timer[id])/float(std::max<uint16_t>(1,world.parameters.gestation_ticks)),0.f,1.f);
  input[17]=std::clamp(float(world.birth_cooldown[id])/float(std::max<uint16_t>(1,world.parameters.birth_cooldown_ticks)),0.f,1.f);
  // Coarse view of richer patches beyond the immediately harvestable cells.
  input[18]=std::clamp(float(view.nearby_energy)/2000.f,0.f,1.f);
  input[19]=std::clamp(float(view.nearby_agents)/8.f,0.f,1.f);
  input[20]=view.nearest_agent==invalid_id?0.f:1.f-std::clamp(float(view.nearest_agent_distance)/float(std::max<uint8_t>(1,view.perception_radius)),0.f,1.f);
  input[21]=last_success_[id]?1.f:-1.f;
  input[22]=float(std::min<uint8_t>(last_action_[id],uint8_t(output_count-1)))/float(output_count-1);
  input[23]=view.nearest_adjacent_agent==invalid_id?0.f:1.f;
  if(view.nearest_patch_cell!=invalid_id){
    const int tx=int(view.nearest_patch_cell%world.width),ty=int(view.nearest_patch_cell/world.width);
    input[24]=std::clamp(float(view.nearest_patch_energy)/4000.f,0.f,1.f);
    input[25]=std::clamp(float(tx-view.x)/float(std::max<uint8_t>(1,view.perception_radius)),-1.f,1.f);
    input[26]=std::clamp(float(ty-view.y)/float(std::max<uint8_t>(1,view.perception_radius)),-1.f,1.f);
    input[27]=std::clamp(float(view.nearest_patch_distance)/float(std::max<uint8_t>(1,view.perception_radius)),0.f,1.f);
  }
  std::array<float,output_count> output{};evaluate(brains_[id],input.data(),output.data());
  size_t best=output_count-1;float best_value=output[best];
  for(size_t i=0;i<output_count-1;++i)if(output[i]>best_value){best=i;best_value=output[i];}
  last_action_[id]=uint8_t(best);++action_counts_[best];
  if(best<4){const uint32_t packed=uint8_t(dx[best])|(uint32_t(uint8_t(dy[best]))<<8);intent={uint32_t(Action::Move),invalid_id,int32_t(packed)};}
  else if(best==4){uint32_t target=uint32_t(view.y)*world.width+uint32_t(view.x);uint32_t richest=world.cells[target].energy;
    for(size_t d=0;d<4;++d){const int x=view.x+dx[d],y=view.y+dy[d];if(!world.inside(x,y))continue;const uint32_t ci=uint32_t(y)*world.width+uint32_t(x);if(world.cells[ci].energy>richest){richest=world.cells[ci].energy;target=ci;}}
    intent={uint32_t(Action::Harvest),target,0};
  }else if(best==5)intent={uint32_t(Action::Attack),view.nearest_adjacent_agent,0};
  else if(best==6)intent={uint32_t(Action::Share),view.nearest_adjacent_agent,std::max(1,view.energy/10)};
  else intent={uint32_t(Action::None),invalid_id,0};
  return true;
}
void RecurrentBrainMod::on_action_result(World&,uint32_t id,uint32_t action,bool succeeded) {
  if(id>=last_success_.size())return;
  // Idle is a deliberate final output, not a failed attempted action; retain
  // the last actual action result rather than feeding a false failure signal.
  if(action==uint32_t(Action::None))return;
  last_success_[id]=uint8_t(succeeded);
  if(succeeded)++successful_actions_;else ++failed_actions_;
}
int32_t RecurrentBrainMod::metabolic_cost(World&,uint32_t id) {
  if(id>=brains_.size())return 0;RecurrentBrain& b=brains_[id];
  const uint32_t milli=uint32_t(b.active_connections())*milli_energy_per_connection+b.compute_remainder;
  const int32_t cost=int32_t(milli/1000u);b.compute_remainder=uint16_t(milli%1000u);return cost;
}
void RecurrentBrainMod::on_birth(World& world,uint32_t child,uint32_t parent_a,uint32_t) {
  if(child>=brains_.size()||parent_a>=brains_.size())return;
  const uint64_t birth_serial=births_++;
  if(mode_==BrainMode::Evolved){
    brains_[child]=brains_[parent_a];
    Rng rng{mix64(seed_for(world.weight_seed,child)^world.tick^birth_serial^brains_[parent_a].hash())};
    mutate_brain(brains_[child],rng);
  }else if(mode_==BrainMode::RandomWeights){
    // Ablation control: descendants receive fresh independent random weights,
    // not the parent's successful or unsuccessful phenotype.
    Rng rng{mix64(seed_for(world.weight_seed,child)^world.tick^birth_serial^0x72616e646f6dULL)};
    initialize_brain(brains_[child],rng);
  }else brains_[child]=RecurrentBrain{};
  brains_[child].state.fill(0.f);brains_[child].compute_remainder=0;last_action_[child]=uint8_t(output_count-1);last_success_[child]=0;live_[child]=1;
}
void RecurrentBrainMod::on_death(World&,uint32_t id) { if(id<live_.size()&&live_[id]){live_[id]=0;++deaths_;} }
void RecurrentBrainMod::inspect_agent(const World& world,uint32_t id,std::ostream& out) const {
  if(id>=brains_.size()){out<<"controller=none";return;}
  out<<"controller=recurrent action="<<action_name(last_action_[id])<<" connections="<<brains_[id].active_connections()<<'/'<<connection_count
     <<" brain_hash="<<brains_[id].hash()<<" last_action_succeeded="<<unsigned(last_success_[id])
     <<" energy="<<(id<world.energy.size()?world.energy[id]:0)<<" position=("<<world.pos_x[id]<<','<<world.pos_y[id]<<')';
}
void RecurrentBrainMod::log_summary(std::ostream& out) const {
  uint64_t connections=0,live=0;
  for(size_t i=0;i<brains_.size();++i)if(live_[i]){connections+=brains_[i].active_connections();++live;}
  out<<"recurrent_controller alive="<<live<<" storage_slots="<<brains_.size()<<" mode="<<(mode_==BrainMode::Evolved?"evolved":mode_==BrainMode::RandomWeights?"random-fixed":"zero-output")
     <<" births="<<births_<<" deaths="<<deaths_<<" successful_actions="<<successful_actions_<<" failed_actions="<<failed_actions_
     <<" mean_active_connections="<<(live?double(connections)/double(live):0.0)<<" actions";
  for(size_t a=0;a<output_count;++a)out<<' '<<action_name(uint8_t(a))<<'='<<action_counts_[a];out<<'\n';
}
void RecurrentBrainMod::write_web_snapshot(const World& world,std::ostream& out) const {
  uint64_t connections=0;for(uint32_t id=0;id<brains_.size();++id)if(world.alive[id])connections+=brains_[id].active_connections();
  out<<"{\"kind\":\"recurrent\",\"alive\":"<<world.living_count()<<",\"mean_active_connections\":"<<(world.living_count()?double(connections)/double(world.living_count()):0.0)<<"}";
}
void RecurrentBrainMod::write_web_agent_json(const World& world,uint32_t id,std::ostream& out) const {
  if(id>=brains_.size()){out<<"{}";return;}
  out<<"{\"kind\":\"recurrent\",\"action\":\""<<action_name(last_action_[id])<<"\",\"connections\":"<<brains_[id].active_connections()
     <<",\"connection_limit\":"<<connection_count<<",\"hidden_units\":"<<hidden_count<<",\"hash\":\""<<brains_[id].hash()<<"\",\"born\":"<<(world.birth_tick[id]==UINT64_MAX?0:world.birth_tick[id])<<",\"last_action_succeeded\":"<<(last_success_[id]?"true":"false")<<"}";
}
uint64_t RecurrentBrainMod::state_hash() const noexcept {
  uint64_t h=mix64(uint64_t(mode_)^births_^uint64_t(deaths_)<<32^successful_actions_^failed_actions_);
  for(size_t i=0;i<brains_.size();++i)h=mix64(h^brains_[i].hash()^uint64_t(last_action_[i])<<48^uint64_t(last_success_[i])<<56^uint64_t(live_[i])<<40);
  for(uint64_t a:action_counts_)h=mix64(h^a);return h;
}
void RecurrentBrainMod::save_state(std::ostream& out) const {
  out<<"RNN4 "<<unsigned(mode_)<<' '<<brains_.size()<<' '<<births_<<' '<<deaths_<<' '<<successful_actions_<<' '<<failed_actions_<<'\n'<<std::setprecision(9);
  for(size_t i=0;i<brains_.size();++i){const RecurrentBrain& b=brains_[i];out<<unsigned(live_[i])<<' '<<unsigned(last_action_[i])<<' '<<unsigned(last_success_[i])<<' '<<b.compute_remainder<<'\n';
    for(float v:b.input_weights)out<<v<<' ';for(float v:b.recurrent_weights)out<<v<<' ';for(float v:b.output_weights)out<<v<<' ';for(float v:b.hidden_bias)out<<v<<' ';for(float v:b.output_bias)out<<v<<' ';for(float v:b.state)out<<v<<' ';for(uint8_t v:b.enabled)out<<unsigned(v)<<' ';out<<'\n';}
  for(uint64_t v:action_counts_)out<<v<<' ';out<<'\n';
}
bool RecurrentBrainMod::load_state(std::istream& in) {
  std::string tag;unsigned mode=0;size_t count=0;if(!(in>>tag>>mode>>count>>births_>>deaths_>>successful_actions_>>failed_actions_)||tag!="RNN4"||mode>2||count!=brains_.size())return false;
  mode_=BrainMode(mode);
  for(size_t i=0;i<count;++i){unsigned live=0,action=0,success=0,remainder=0;if(!(in>>live>>action>>success>>remainder)||live>1||action>=output_count||success>1||remainder>=1000)return false;live_[i]=uint8_t(live);last_action_[i]=uint8_t(action);last_success_[i]=uint8_t(success);RecurrentBrain& b=brains_[i];b.compute_remainder=uint16_t(remainder);
    auto read_floats=[&](auto& values){for(float& v:values)if(!(in>>v)||!std::isfinite(v))return false;return true;};
    if(!read_floats(b.input_weights)||!read_floats(b.recurrent_weights)||!read_floats(b.output_weights)||!read_floats(b.hidden_bias)||!read_floats(b.output_bias)||!read_floats(b.state))return false;
    for(uint8_t& v:b.enabled){unsigned value=0;if(!(in>>value)||value>1)return false;v=uint8_t(value);}
  }
  for(uint64_t& v:action_counts_)if(!(in>>v))return false;return true;
}
} // namespace sim::brain

extern "C" sim::Mod* sim_create_mod_v1(){return new sim::brain::RecurrentBrainMod();}
extern "C" void sim_destroy_mod_v1(sim::Mod* mod){delete mod;}
