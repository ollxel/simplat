// F8 NEAT brain mod. Deterministic by construction: every random draw comes
// from a splitmix64 stream seeded by (world seed, agent id, generation), and no
// container iteration order depends on hashing or pointer values.
#include "neat_brain.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <climits>
#include <iomanip>
#include <iostream>
#include <istream>
#include <limits>
#include <ostream>
#include <string>

namespace sim {
namespace neat {
namespace {

constexpr float weight_limit = 4.0f;

NodeType node_type_for(uint32_t id) noexcept {
    if (id < input_count) return NodeType::Input;
    if (id == bias_node) return NodeType::Bias;
    if (id < first_hidden_node) return NodeType::Output;
    return NodeType::Hidden;
}

} // namespace

Rng make_rng(uint64_t seed) noexcept {
    Rng rng;
    rng.state = seed ? seed : 0x9e3779b97f4a7c15ULL;
    return rng;
}

uint64_t Rng::next() noexcept {
    state += 0x9E3779B97F4A7C15ULL;
    uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

float Rng::uniform() noexcept { return float((next() >> 40) * (1.0 / 16777216.0)); }

float Rng::signed_unit() noexcept { return uniform() * 2.0f - 1.0f; }

uint32_t Rng::below(uint32_t bound) noexcept { return bound ? uint32_t(next() % bound) : 0u; }

uint64_t rng_seed_for(uint64_t world_seed, uint32_t agent, uint32_t generation) noexcept {
    uint64_t h = mix64(world_seed ^ 0x6e6561745f627261ULL);
    h = mix64(h ^ (uint64_t(agent) * 0xd1b54a32d192ed03ULL));
    h = mix64(h ^ (uint64_t(generation) * 0x9e3779b97f4a7c15ULL));
    return h;
}

void sort_connections(Genome& genome) {
    std::sort(genome.connections.begin(), genome.connections.end(),
                     [](const Connection& a, const Connection& b) {
                         return a.to < b.to || (a.to == b.to && a.from < b.from);
                     });
}

Genome make_genome(Rng& rng) {
    Genome genome;
    genome.nodes.reserve(first_hidden_node);
    for (uint32_t i = 0; i < uint32_t(input_count); ++i) genome.nodes.push_back({i, NodeType::Input});
    genome.nodes.push_back({bias_node, NodeType::Bias});
    for (uint32_t o = 0; o < uint32_t(output_count); ++o)
        genome.nodes.push_back({first_output_node + o, NodeType::Output});
    uint32_t innovation = 0;
    for (uint32_t o = 0; o < uint32_t(output_count); ++o) {
        const uint32_t to=first_output_node+o;
        genome.connections.push_back({bias_node,to,innovation++,rng.signed_unit()*2.0f,true});
        uint32_t selected[8];size_t selected_count=0;
        while(selected_count<8){const uint32_t input=rng.below(uint32_t(input_count));bool duplicate=false;for(size_t i=0;i<selected_count;++i)duplicate|=selected[i]==input;if(duplicate)continue;selected[selected_count++]=input;genome.connections.push_back({input,to,innovation++,rng.signed_unit()*2.0f,true});}
    }
    sort_connections(genome);
    genome.fitness = 0.0f;
    genome.generation = 1;
    genome.species = 0;
    return genome;
}

uint64_t genome_hash(const Genome& genome) noexcept {
    uint64_t h = 0x67656e6f6d655f31ULL;
    for (const Node& n : genome.nodes)
        h = mix64(h ^ uint64_t(n.id) ^ (uint64_t(n.type) << 32) ^ 0x6e6f6465ULL);
    for (const Connection& c : genome.connections) {
        const uint32_t bits = std::bit_cast<uint32_t>(c.weight);
        h = mix64(h ^ ((uint64_t(c.from) << 32) | uint64_t(c.to)) ^ uint64_t(bits) ^
                  (c.enabled ? 0x656e6162ULL : 0ULL) ^ (uint64_t(c.innovation) << 17));
    }
    return h;
}

uint64_t Genome::hash() const noexcept { return genome_hash(*this); }
bool Genome::valid() const noexcept { return valid_genome(*this); }

bool valid_genome(const Genome& genome) noexcept {
    if (genome.nodes.size() < first_hidden_node || genome.nodes.size() > max_genome_nodes)
        return false;
    for (size_t i = 0; i < genome.nodes.size(); ++i) {
        const Node& n = genome.nodes[i];
        if (n.id != i) return false;
        if (n.type != node_type_for(uint32_t(i))) return false;
    }
    if (genome.connections.size() > max_genome_connections) return false;
    for (size_t i = 0; i < genome.connections.size(); ++i) {
        const Connection& c = genome.connections[i];
        if (c.from >= genome.nodes.size() || c.to >= genome.nodes.size() || c.from == c.to)
            return false;
        if (genome.nodes[c.from].type == NodeType::Output) return false;
        if (genome.nodes[c.to].type == NodeType::Input ||
            genome.nodes[c.to].type == NodeType::Bias)
            return false;
        if (!std::isfinite(c.weight) || std::fabs(c.weight) > weight_limit + 0.0001f) return false;
        if (i) {
            const Connection& p = genome.connections[i - 1];
            if (p.to > c.to || (p.to == c.to && p.from >= c.from)) return false;
        }
    }
    return true;
}

bool mutate(Genome& genome, Rng& rng, uint32_t& next_node, uint32_t& next_innovation,
            float weight_rate, float weight_step, float node_rate, float link_rate) {
    for (Connection& c : genome.connections) {
        if (rng.uniform() < weight_rate) {
            c.weight += rng.signed_unit() * weight_step;
            c.weight = std::clamp(c.weight, -weight_limit, weight_limit);
        }
    }
    if (rng.uniform() < node_rate && genome.nodes.size() < max_genome_nodes) {
        size_t enabled = 0;
        for (const Connection& c : genome.connections) if (c.enabled) ++enabled;
        if (enabled) {
            size_t pick = size_t(rng.below(uint32_t(enabled)));
            for (size_t i=0;i<genome.connections.size();++i) {
                Connection& c=genome.connections[i];
                if (!c.enabled) continue;
                if (pick) { --pick; continue; }
                const Connection original=c;
                c.enabled = false;
                const uint32_t hidden = uint32_t(genome.nodes.size());
                next_node=std::max(next_node,hidden+1);
                genome.nodes.push_back({hidden, NodeType::Hidden});
                genome.connections.push_back({original.from, hidden, next_innovation++, 1.0f, true});
                genome.connections.push_back({hidden, original.to, next_innovation++, original.weight, true});
                break;
            }
        }
    }
    if (rng.uniform() < link_rate && genome.connections.size() < max_genome_connections) {
        for (int attempt = 0; attempt < 8; ++attempt) {
            const Node& from = genome.nodes[rng.below(uint32_t(genome.nodes.size()))];
            const Node& to = genome.nodes[rng.below(uint32_t(genome.nodes.size()))];
            if (from.type == NodeType::Output) continue;
            if (to.type == NodeType::Input || to.type == NodeType::Bias) continue;
            if (from.id == to.id) continue;
            bool duplicate = false;
            for (const Connection& c : genome.connections)
                if (c.from == from.id && c.to == to.id) { duplicate = true; break; }
            if (duplicate) continue;
            genome.connections.push_back({from.id, to.id, next_innovation++, rng.signed_unit(), true});
            break;
        }
    }
    sort_connections(genome);
    return valid_genome(genome);
}

void crossover_into(const Genome& a,const Genome& b,Genome& child,Rng& rng) {
    const bool a_fitter = a.fitness != b.fitness ? a.fitness > b.fitness
                                                 : a.connections.size() >= b.connections.size();
    const Genome& fit = a_fitter ? a : b;
    const Genome& other = a_fitter ? b : a;
    child.nodes.assign(fit.nodes.begin(),fit.nodes.end());child.connections.clear();
    for (const Connection& ca : fit.connections) {
        Connection copy = ca;
        for (const Connection& cb : other.connections) {
            if (cb.from != ca.from || cb.to != ca.to) continue;
            copy.weight = rng.uniform() < 0.5f ? ca.weight : cb.weight;
            copy.enabled = ca.enabled && cb.enabled;
            break;
        }
        child.connections.push_back(copy);
    }
    child.generation = std::max(a.generation, b.generation);
    sort_connections(child);
}

Genome crossover(const Genome& a, const Genome& b, Rng& rng) {
    Genome child;crossover_into(a,b,child,rng);
    return child;
}

float compatibility(const Genome& a, const Genome& b) noexcept {
    size_t i = 0, j = 0, matching = 0, disjoint = 0, excess = 0;
    float weight_delta = 0.0f;
    while (i < a.connections.size() || j < b.connections.size()) {
        if (i == a.connections.size()) { excess += b.connections.size() - j; break; }
        if (j == b.connections.size()) { excess += a.connections.size() - i; break; }
        const Connection& ca = a.connections[i];
        const Connection& cb = b.connections[j];
        const bool a_first = ca.to < cb.to || (ca.to == cb.to && ca.from < cb.from);
        const bool b_first = cb.to < ca.to || (cb.to == ca.to && cb.from < ca.from);
        if (a_first) { ++disjoint; ++i; }
        else if (b_first) { ++disjoint; ++j; }
        else {
            ++matching;
            weight_delta += std::fabs(ca.weight - cb.weight);
            ++i;
            ++j;
        }
    }
    const float n = float(std::max<size_t>(1, std::max(a.connections.size(), b.connections.size())));
    return (float(excess) + float(disjoint)) / n +
           0.4f * (weight_delta / float(std::max<size_t>(1, matching)));
}

void evaluate(const Genome& genome, const float* inputs, size_t input_size, float* outputs,
              std::vector<float>& scratch) {
    const uint32_t max_id = genome.nodes.back().id;
    if (scratch.size() <= size_t(max_id)) scratch.resize(size_t(max_id) + 1);
    std::fill(scratch.begin(), scratch.begin() + size_t(max_id) + 1, 0.0f);
    for (size_t i = 0; i < input_size && i < input_count; ++i) scratch[i] = inputs[i];
    scratch[bias_node] = 1.0f;
    // Feed-forward order: hidden nodes ascending (new ids are always created
    // downstream), then the fixed output band.
    for (int pass = 0; pass < 2; ++pass) {
        for (const Node& node : genome.nodes) {
            const bool is_output = node.type == NodeType::Output;
            if ((pass == 0) == is_output) continue;
            if (node.type == NodeType::Input || node.type == NodeType::Bias) continue;
            float sum = 0.0f;
            auto it = std::lower_bound(genome.connections.begin(), genome.connections.end(),
                                       node.id, [](const Connection& c, uint32_t id) {
                                           return c.to < id;
                                       });
            for (; it != genome.connections.end() && it->to == node.id; ++it)
                if (it->enabled) sum += scratch[it->from] * it->weight;
            scratch[node.id] = std::tanh(sum);
        }
    }
    for (size_t o = 0; o < output_count; ++o) outputs[o] = scratch[first_output_node + o];
}

std::vector<uint32_t> speciate(const std::vector<const Genome*>& genomes, float threshold) {
    std::vector<uint32_t> ids(genomes.size(), 0u);
    std::vector<const Genome*> representatives;
    for (size_t i = 0; i < genomes.size(); ++i) {
        uint32_t assigned = UINT32_MAX;
        for (size_t s = 0; s < representatives.size(); ++s) {
            if (compatibility(*genomes[i], *representatives[s]) <= threshold) {
                assigned = uint32_t(s);
                break;
            }
        }
        if (assigned == UINT32_MAX) {
            assigned = uint32_t(representatives.size());
            representatives.push_back(genomes[i]);
        }
        ids[i] = assigned;
    }
    return ids;
}

// ---------------------------------------------------------------------------
// 2D world adapter and bounded evolutionary buffers
// ---------------------------------------------------------------------------
void NeatBrainMod::on_register(ModRegistrar& registrar) {
    registrar.add_component("sim.neat_brain.genomes");
}

void NeatBrainMod::reserve_genome(Genome& genome) {
    genome.nodes.reserve(max_genome_nodes);
    genome.connections.reserve(max_genome_connections);
}

void NeatBrainMod::copy_genome(const Genome& source,Genome& target) {
    target.nodes.assign(source.nodes.begin(),source.nodes.end());
    target.connections.assign(source.connections.begin(),source.connections.end());
    target.fitness=source.fitness;target.generation=source.generation;target.species=source.species;
}

void NeatBrainMod::on_attach(World& world,uint32_t) {
    enabled_=true;const size_t capacity=world.agent_capacity();genomes_.resize(capacity);offspring_.resize(capacity);
    last_action_.assign(capacity,uint8_t(behavior_count-1));species_of_.assign(capacity,0);fitness_.assign(capacity,0.f);
    previous_x_.assign(capacity,-1);previous_y_.assign(capacity,-1);stuck_ticks_.assign(capacity,0);
    recent_cells_.assign(capacity*visit_history_size,invalid_id);recent_cursor_.assign(capacity,0);
    failed_action_.assign(capacity,0xffu);failed_streak_.assign(capacity,0);
    action_histograms_.assign(capacity*behavior_count,0);decision_energy_.assign(capacity,0);decision_valid_.assign(capacity,0);
    offspring_parent_.assign(capacity,invalid_id);offspring_credit_tick_.assign(capacity,UINT64_MAX);
    active_ids_.reserve(capacity);representative_ids_.reserve(capacity);species_sizes_.assign(capacity,0);species_group_of_.assign(capacity,0);species_members_.resize(capacity);species_offsets_.assign(capacity+1,0);species_cursor_.assign(capacity+1,0);cluster_species_ids_.reserve(capacity);previous_species_ids_.reserve(capacity);previous_species_representatives_.reserve(capacity);
    scratch_.resize(max_genome_nodes+1,0.f);action_counts_.fill(0);
    for(size_t id=0;id<capacity;++id){reserve_genome(genomes_[id]);reserve_genome(offspring_[id]);Rng rng=make_rng(rng_seed_for(world.weight_seed,uint32_t(id),1));Genome initial=make_genome(rng);copy_genome(initial,genomes_[id]);}
    active_ids_.clear();
    for(Id id=0;id<world.alive.size();++id)if(world.alive[id])active_ids_.push_back(id);
    generation_=1;species_next_=1;next_species_lineage_=1;active_species_count_=0;next_node_=first_hidden_node;next_innovation_=4096;
}

bool NeatBrainMod::on_agent_tick(World& world,uint32_t agent,const AgentView& view,ActionIntent& intent) {
    if(!enabled_||agent>=genomes_.size())return false;
    decision_energy_[agent]=view.energy;decision_valid_[agent]=1;
    const int prior_x=previous_x_[agent],prior_y=previous_y_[agent];
    const bool just_moved=prior_x>=0&&(prior_x!=view.x||prior_y!=view.y);
    if(prior_x==view.x&&prior_y==view.y){if(stuck_ticks_[agent]<UINT16_MAX)++stuck_ticks_[agent];}else stuck_ticks_[agent]=0;
    const size_t history_base=size_t(agent)*visit_history_size;
    if(just_moved){recent_cells_[history_base+recent_cursor_[agent]]=uint32_t(prior_y)*world.width+uint32_t(prior_x);recent_cursor_[agent]=uint8_t((recent_cursor_[agent]+1)%visit_history_size);}
    previous_x_[agent]=view.x;previous_y_[agent]=view.y;
    auto visit_age=[&](uint32_t cell)->int{for(size_t age=0;age<visit_history_size;++age){const size_t slot=(size_t(recent_cursor_[agent])+visit_history_size-1-age)%visit_history_size;if(recent_cells_[history_base+slot]==cell)return int(age);}return -1;};
    const uint32_t current_cell=uint32_t(view.y)*world.width+uint32_t(view.x);const int current_revisit=visit_age(current_cell);
    if(just_moved){
        if(current_revisit>=0){
            if(stuck_ticks_[agent]<UINT16_MAX)++stuck_ticks_[agent];
            fitness_[agent]-=0.025f+0.020f*float(visit_history_size-size_t(current_revisit))/float(visit_history_size);
        }else fitness_[agent]+=0.015f;
    }
    float in[input_count]{};auto unit=[](float x){return std::clamp(x,0.f,1.f);};
    const float energy_scale=float(std::max(1,view.max_energy));
    in[0]=unit(float(view.energy)/energy_scale);in[1]=unit(float(view.hp)/float(std::max(1,view.max_hp)));
    in[2]=float(view.fertility)/3.f;const Cell& here=world.cell(view.x,view.y);in[3]=unit(float(here.energy)/5000.f);
    if(view.nearest_energy_cell!=invalid_id){const int tx=int(view.nearest_energy_cell%world.width),ty=int(view.nearest_energy_cell/world.width);const int d=std::abs(tx-view.x)+std::abs(ty-view.y);in[4]=unit(float(world.cells[view.nearest_energy_cell].energy)/5000.f);in[5]=std::clamp(float(tx-view.x)/float(std::max(1,int(view.perception_radius))),-1.f,1.f);in[6]=std::clamp(float(ty-view.y)/float(std::max(1,int(view.perception_radius))),-1.f,1.f);if(d==0)in[5]=in[6]=0.f;}
    in[7]=std::clamp(float(view.energy_gradient_x)/2000.f,-1.f,1.f);in[8]=std::clamp(float(view.energy_gradient_y)/2000.f,-1.f,1.f);
    static constexpr int8_t dx[4]={0,1,0,-1},dy[4]={-1,0,1,0};
    for(size_t d=0;d<4;++d){const int x=view.x+dx[d],y=view.y+dy[d];if(!world.inside(x,y))continue;const Cell& c=world.cell(x,y);in[9+d]=unit(float(c.energy)/3000.f);const uint32_t ci=uint32_t(y)*world.width+uint32_t(x);in[13+d]=c.terrain!=Terrain::Water&&!c.obstacle_hp&&!world.cell_occupied(ci)?1.f:0.f;}
    in[17]=unit(float(view.nearby_allies)/8.f);in[18]=unit(float(view.nearby_enemies)/8.f);
    in[19]=view.nearest_ally==invalid_id?0.f:1.f-float(view.nearest_ally_distance)/float(std::max(1,int(view.perception_radius)));
    in[20]=view.nearest_enemy==invalid_id?0.f:1.f-float(view.nearest_enemy_distance)/float(std::max(1,int(view.perception_radius)));
    if(view.nearest_ally!=invalid_id)in[21]=std::clamp(float(world.energy[view.nearest_ally]-view.energy)/energy_scale,-1.f,1.f);
    in[22]=unit(float(world.gestation_timer[agent])/float(std::max<uint16_t>(1,world.parameters.gestation_ticks)));in[23]=float(view.terrain)/float(uint8_t(Terrain::Water));
    auto direction=[&](uint32_t cell,size_t offset){if(cell==invalid_id)return;const int tx=int(cell%world.width),ty=int(cell/world.width);in[offset]=std::clamp(float(tx-view.x)/float(std::max(1,int(view.perception_radius))),-1.f,1.f);in[offset+1]=std::clamp(float(ty-view.y)/float(std::max(1,int(view.perception_radius))),-1.f,1.f);};
    if(view.nearest_battery_cell!=invalid_id){in[24]=unit(float(view.nearest_battery_energy)/float(std::max<uint16_t>(1,world.parameters.battery_capacity)));direction(view.nearest_battery_cell,25);}
    if(view.nearest_generator_cell!=invalid_id){in[27]=unit(float(view.nearest_generator_energy)/float(std::max<uint16_t>(1,world.parameters.generator_capacity)));direction(view.nearest_generator_cell,28);}
    in[30]=unit(float(view.nearby_blocks)/8.f);in[31]=float(view.open_exits)/4.f;
    uint32_t recent_count=0,local_assets=0,local_walls=0;
    for(size_t i=0;i<visit_history_size;++i)recent_count+=recent_cells_[history_base+i]!=invalid_id;
    for(int y=std::max(0,view.y-3);y<=std::min<int>(world.height-1,view.y+3);++y)for(int x=std::max(0,view.x-3);x<=std::min<int>(world.width-1,view.x+3);++x){const Cell& c=world.cell(x,y);if(c.block==BlockType::Battery||c.block==BlockType::Generator)++local_assets;else if(c.energy>=100&&c.fertility)++local_assets;if(c.block==BlockType::Wall)++local_walls;}
    in[32]=unit(float(stuck_ticks_[agent])/10.f);in[33]=unit(float(recent_count)/8.f);
    for(size_t d=0;d<4;++d){const int x=view.x+dx[d],y=view.y+dy[d];if(world.inside(x,y)){const uint32_t ci=uint32_t(y)*world.width+uint32_t(x);const int age=visit_age(ci);if(age>=0)in[34+d]=std::max(0.f,1.f-float(age)/float(visit_history_size));}}
    in[38]=unit(float(failed_streak_[agent])/6.f);in[39]=unit(float(std::min<uint32_t>(4,local_assets))*0.16f+float(std::min<uint16_t>(4,view.nearby_allies))*0.12f+float(std::min<uint16_t>(2,view.nearby_enemies))*0.18f+float(std::min<uint32_t>(3,local_walls))*0.05f);
    float out[output_count]{};evaluate(genomes_[agent],in,input_count,out,scratch_);
    static constexpr int8_t adx[4]={0,1,0,-1},ady[4]={-1,0,1,0};
    auto build_site=[&](BlockType type){for(size_t d=0;d<4;++d){const int x=view.x+adx[d],y=view.y+ady[d];if(!world.inside(x,y))continue;const uint32_t ci=uint32_t(y)*world.width+uint32_t(x);const Cell& c=world.cell(x,y);if(c.terrain==Terrain::Water||c.obstacle_hp||world.cell_occupied(ci))continue;if(type==BlockType::Generator&&c.block==BlockType::Generator&&!c.generator_active)return world.can_build_structure(type,ci);if(c.block==BlockType::Empty&&world.can_build_structure(type,ci))return true;}return false;};
    auto wall_site_score=[&](uint32_t target){
        if(!world.can_build_wall(target)||world.cell_occupied(target))return -100.f;
        const int tx=int(target%world.width),ty=int(target/world.width);uint32_t assets=0,walls=0;
        for(int y=std::max(0,ty-2);y<=std::min<int>(world.height-1,ty+2);++y)for(int x=std::max(0,tx-2);x<=std::min<int>(world.width-1,tx+2);++x){if(x==tx&&y==ty)continue;const Cell& c=world.cell(x,y);if(c.block==BlockType::Battery||c.block==BlockType::Generator)assets+=3;else if(c.fertility&&c.energy>=80)assets+=2;else if(c.energy>=250)++assets;if(c.block==BlockType::Wall)++walls;}
        float score=float(std::min<uint32_t>(assets,8))*0.12f+float(std::min<uint32_t>(walls,2))*0.22f;
        if((assets<2&&walls==0&&view.nearby_enemies==0)||(view.nearby_allies==0&&view.nearby_enemies==0))return -100.f;
        score+=float(std::min<uint16_t>(view.nearby_allies,4))*0.14f+float(std::min<uint16_t>(view.nearby_enemies,2))*0.10f;
        if(view.nearest_enemy!=invalid_id){const int ex=world.pos_x[view.nearest_enemy]-view.x,ey=world.pos_y[view.nearest_enemy]-view.y,wx=tx-view.x,wy=ty-view.y;if(ex*wx+ey*wy>0)score+=0.42f;}
        if(assets>=2&&view.nearby_allies)score+=0.25f;if(walls&&view.nearby_allies)score+=0.16f;return score;
    };
    float best_wall_site=-100.f;for(size_t d=0;d<4;++d){const int x=view.x+adx[d],y=view.y+ady[d];if(world.inside(x,y))best_wall_site=std::max(best_wall_site,wall_site_score(uint32_t(y)*world.width+uint32_t(x)));}
    bool available[output_count]{};uint8_t direction_age[4]={255,255,255,255};uint8_t fresh_exits=0;
    for(size_t d=0;d<4;++d){const int x=view.x+adx[d],y=view.y+ady[d];if(world.inside(x,y)){const Cell& c=world.cell(x,y);const uint32_t ci=uint32_t(y)*world.width+uint32_t(x);available[d]=c.terrain!=Terrain::Water&&!c.obstacle_hp&&c.block!=BlockType::Wall&&!world.cell_occupied(ci)&&!(just_moved&&x==prior_x&&y==prior_y);const int age=visit_age(ci);if(age>=0){direction_age[d]=uint8_t(age);out[d]-=0.18f+0.18f*float(visit_history_size-size_t(age))/float(visit_history_size);}else if(available[d])++fresh_exits;}}
    if(fresh_exits)for(size_t d=0;d<4;++d)if(direction_age[d]!=255)available[d]=false;
    available[4]=view.nearest_energy_cell!=invalid_id&&world.cells[view.nearest_energy_cell].energy>0&&view.energy<view.max_energy;
    available[5]=view.nearest_enemy!=invalid_id&&view.nearest_enemy_distance<=1;
    available[6]=view.nearest_ally!=invalid_id&&view.nearest_ally_distance<=1&&view.energy>std::max(300,view.max_energy/2)+1&&world.energy[view.nearest_ally]<world.max_energy[view.nearest_ally]-30;
    available[7]=!world.gestation_timer[agent]&&!world.birth_cooldown[agent]&&world.living_count()<world.carrying_capacity()&&view.energy>=std::max(1800,int(world.parameters.birth_energy_cost)*3);
    const int32_t reserve=std::max(250,view.max_energy/6);
    available[8]=!world.build_cooldown[agent]&&view.open_exits>=3&&view.energy>=int(world.parameters.wall_build_cost)+reserve&&best_wall_site>=0.52f;
    available[9]=!world.build_cooldown[agent]&&view.energy>=int(world.parameters.battery_build_cost)+reserve&&build_site(BlockType::Battery);
    available[10]=!world.build_cooldown[agent]&&view.energy>=int(world.parameters.generator_contribution)+reserve&&build_site(BlockType::Generator);
    available[11]=false;
    for(size_t d=0;d<4&&!available[11];++d){const int x=view.x+adx[d],y=view.y+ady[d];if(!world.inside(x,y))continue;const Cell& c=world.cell(x,y);if(c.block==BlockType::Battery){const bool can_draw=view.energy<view.max_energy/2&&c.block_energy>0;const bool can_deposit=view.energy>view.max_energy/2&&c.block_energy<world.parameters.battery_capacity;available[11]=can_draw||can_deposit;}else if(c.block==BlockType::Generator&&c.generator_active)available[11]=view.energy<view.max_energy/2&&c.block_energy>0;}
    available[12]=false;
    if(view.energy>=2&&(view.open_exits<=1||stuck_ticks_[agent]>=3))for(size_t d=0;d<4;++d){const int x=view.x+adx[d],y=view.y+ady[d];if(world.inside(x,y)){const Cell& c=world.cell(x,y);if(c.block==BlockType::Wall||c.obstacle_hp){available[12]=true;break;}}}
    if(available[8])out[8]+=0.14f+best_wall_site*0.16f;
    if(available[6])out[6]+=0.08f+float(std::min<uint16_t>(view.nearby_allies,3))*0.035f;
    if(available[10]&&view.nearby_allies)out[10]+=0.06f;
    if(failed_streak_[agent]){const uint8_t failed=failed_action_[agent];const float penalty=0.10f*float(std::min<uint8_t>(4,failed_streak_[agent]));if(failed==uint8_t(Action::Move)){for(size_t d=0;d<4;++d)out[d]-=penalty;}else if(failed>=uint8_t(Action::Harvest)&&failed<=uint8_t(Action::Break))out[size_t(failed)+2]-=penalty;}
    size_t best=output_count;float best_score=0.05f;for(size_t i=0;i<output_count;++i)if(available[i]&&out[i]>best_score){best_score=out[i];best=i;}
    const bool idle=best==output_count;size_t behavior=idle?behavior_count-1:best;
    if(view.energy<view.max_energy/3){
        uint32_t source=invalid_id;int source_distance=INT_MAX;enum class Source:uint8_t{None,Nutrient,Battery,Generator};Source kind=Source::None;
        auto consider=[&](uint32_t cell,Source type,uint32_t amount){if(cell==invalid_id||!amount)return;const int d=std::abs(int(cell%world.width)-view.x)+std::abs(int(cell/world.width)-view.y);if(d<source_distance||(d==source_distance&&type==Source::Nutrient)){source=cell;source_distance=d;kind=type;}};
        if(view.nearest_energy_cell!=invalid_id)consider(view.nearest_energy_cell,Source::Nutrient,world.cells[view.nearest_energy_cell].energy);
        consider(view.nearest_battery_cell,Source::Battery,view.nearest_battery_energy);consider(view.nearest_generator_cell,Source::Generator,view.nearest_generator_energy);
        // At critical reserves, discharge an adjacent infrastructure store before
        // taking a distant natural patch. This gives batteries/generators a real
        // emergency role instead of leaving charged stores untouched beside hungry agents.
        if(view.nearest_battery_cell!=invalid_id&&view.nearest_battery_distance<=1&&view.nearest_battery_energy){source=view.nearest_battery_cell;source_distance=view.nearest_battery_distance;kind=Source::Battery;}
        if(view.nearest_generator_cell!=invalid_id&&view.nearest_generator_distance<=1&&view.nearest_generator_energy){source=view.nearest_generator_cell;source_distance=view.nearest_generator_distance;kind=Source::Generator;}
        if(source!=invalid_id){
            if(kind==Source::Nutrient&&source_distance<=view.perception_radius){intent={uint32_t(Action::Harvest),source,0};behavior=4;}
            else if(kind!=Source::Nutrient&&source_distance<=1){intent={uint32_t(Action::Transfer),source,-1};behavior=11;}
            else{
                static constexpr int8_t sx[4]={0,1,0,-1},sy[4]={-1,0,1,0};int chosen=-1,best_distance=source_distance;
                const int start=int((agent+world.tick)%4);for(int k=0;k<4;++k){const int d=(start+k)%4,x=view.x+sx[d],y=view.y+sy[d];if(!world.inside(x,y))continue;const Cell& c=world.cell(x,y);const uint32_t ci=uint32_t(y)*world.width+uint32_t(x);if(c.terrain==Terrain::Water||c.obstacle_hp||c.block==BlockType::Wall||world.cell_occupied(ci)||(just_moved&&x==prior_x&&y==prior_y)||(fresh_exits&&visit_age(ci)>=0))continue;const int distance=std::abs(int(source%world.width)-x)+std::abs(int(source/world.width)-y);if(distance<best_distance){best_distance=distance;chosen=d;}}
                if(chosen>=0){const uint32_t packed=uint8_t(sx[chosen])|(uint32_t(uint8_t(sy[chosen]))<<8);intent={uint32_t(Action::Move),invalid_id,int32_t(packed)};behavior=size_t(chosen);}
            }
        }
        if(behavior==(idle?behavior_count-1:best)&&(stuck_ticks_[agent]>=3||view.open_exits<=1)){
            uint32_t obstacle=invalid_id;static constexpr int8_t sx[4]={0,1,0,-1},sy[4]={-1,0,1,0};for(int d=0;d<4;++d){const int x=view.x+sx[d],y=view.y+sy[d];if(!world.inside(x,y))continue;const uint32_t ci=uint32_t(y)*world.width+uint32_t(x);const Cell& c=world.cell(x,y);if(c.block==BlockType::Wall||c.obstacle_hp){obstacle=ci;break;}}
            if(obstacle!=invalid_id){intent={uint32_t(Action::Break),obstacle,0};behavior=12;}
        }
    }
    // Escape low-energy and unproductive idle loops with deterministic
    // nutrient-aware exploration. Tie order rotates with agent/tick.
    if(behavior==(idle?behavior_count-1:best)&&(stuck_ticks_[agent]>=3||view.energy<view.max_energy/6||current_revisit>=0||failed_streak_[agent]>=3)){
        int chosen=-1,best_score=INT_MIN;
        if(current_revisit>=0&&fresh_exits==0){
            // Search a bounded local frontier, then choose the best reachable
            // unexplored patch instead of orbiting the nearest depleted cells.
            constexpr int radius=8,side=radius*2+1,total=side*side,center=radius;
            std::array<uint16_t,total> queue{};std::array<int8_t,total> first_dir{};std::array<uint8_t,total> seen{},depth{};
            size_t head=0,tail=0;queue[tail++]=uint16_t(center);seen[center]=1;first_dir[center]=-1;
            int frontier_score=INT_MIN;
            while(head<tail){
                const int node=queue[head++],lx=node%side,ly=node/side,x=view.x+lx-radius,y=view.y+ly-radius;
                for(int k=0;k<4;++k){
                    const int d=(k+int(agent+world.tick))%4,nx=x+adx[d],ny=y+ady[d];
                    if(nx<view.x-radius||nx>view.x+radius||ny<view.y-radius||ny>view.y+radius||!world.inside(nx,ny))continue;
                    const int qx=nx-view.x+radius,qy=ny-view.y+radius,qi=qy*side+qx;if(seen[qi])continue;
                    const uint32_t ci=uint32_t(ny)*world.width+uint32_t(nx);const Cell& c=world.cell(nx,ny);
                    if(c.terrain==Terrain::Water||c.obstacle_hp||c.block==BlockType::Wall||world.cell_occupied(ci))continue;
                    seen[qi]=1;first_dir[qi]=node==center?int8_t(d):first_dir[node];depth[qi]=uint8_t(depth[node]+1);queue[tail++]=uint16_t(qi);
                    if(visit_age(ci)<0){
                        const int score=int(std::min<uint32_t>(c.energy,6000u)/20u)+int(c.fertility)*75+(c.terrain==Terrain::Bush?24:0)-int(depth[qi])*18;
                        if(score>frontier_score){frontier_score=score;chosen=first_dir[qi];}
                    }
                }
            }
        }
        const int start=int((agent+world.tick)%4);
        if(chosen<0)for(int k=0;k<4;++k){const int d=(start+k)%4,x=view.x+adx[d],y=view.y+ady[d];if(!world.inside(x,y))continue;
            const uint32_t ci=uint32_t(y)*world.width+uint32_t(x);const Cell& c=world.cell(x,y);
            if(c.terrain==Terrain::Water||c.obstacle_hp||c.block==BlockType::Wall||world.cell_occupied(ci)||(just_moved&&x==prior_x&&y==prior_y))continue;
            const int age=visit_age(ci);if(fresh_exits&&age>=0)continue;
            const int score=int(std::min<uint32_t>(c.energy,4000u)/4)+int(c.fertility)*180+(c.terrain==Terrain::Bush?20:0)-(age>=0?1000-age*30:0);
            if(score>best_score){best_score=score;chosen=d;}
        }
        if(chosen>=0){const uint32_t packed=uint8_t(adx[chosen])|(uint32_t(uint8_t(ady[chosen]))<<8);intent={uint32_t(Action::Move),invalid_id,int32_t(packed)};behavior=size_t(chosen);}
        else if(view.open_exits<=1){for(size_t d=0;d<4;++d){const int x=view.x+adx[d],y=view.y+ady[d];if(world.inside(x,y)){const uint32_t ci=uint32_t(y)*world.width+uint32_t(x);const Cell& c=world.cell(x,y);if(c.block==BlockType::Wall||c.obstacle_hp){intent={uint32_t(Action::Break),ci,0};behavior=12;break;}}}}
    }
    if(behavior==(idle?behavior_count-1:best)){if(idle)intent={uint32_t(Action::None),invalid_id,0};else choose_intent(world,agent,view,intent,best);}
    last_action_[agent]=uint8_t(behavior);++action_counts_[behavior];++action_histograms_[size_t(agent)*behavior_count+behavior];return true;
}

void NeatBrainMod::choose_intent(World& world,uint32_t agent,const AgentView& view,ActionIntent& intent,size_t output) {
    auto set=[&](Action action,uint32_t target=invalid_id,int32_t argument=0){intent={uint32_t(action),target,argument};};
    if(output<4){static constexpr int8_t dx[4]={0,1,0,-1},dy[4]={-1,0,1,0};const uint32_t packed=uint8_t(dx[output])|(uint32_t(uint8_t(dy[output]))<<8);set(Action::Move,invalid_id,int32_t(packed));return;}
    switch(output){case 4:set(Action::Harvest,view.nearest_energy_cell);break;case 5:set(Action::Attack,view.nearest_enemy_distance<=1?view.nearest_enemy:invalid_id);break;case 6:set(Action::Share,view.nearest_ally_distance<=1?view.nearest_ally:invalid_id,150);break;case 7:set(Action::Divide);break;
      case 8:case 9:case 10:{static constexpr int8_t dx[4]={0,1,0,-1},dy[4]={-1,0,1,0};uint32_t target=invalid_id;float best_score=-100.f;const BlockType type=output==8?BlockType::Wall:output==9?BlockType::Battery:BlockType::Generator;for(int k=0;k<4;++k){const int d=(int(agent+world.tick)%4+k)%4,x=view.x+dx[d],y=view.y+dy[d];if(!world.inside(x,y))continue;const uint32_t ci=uint32_t(y)*world.width+uint32_t(x);const Cell& c=world.cell(x,y);if(c.terrain==Terrain::Water||c.obstacle_hp||world.cell_occupied(ci))continue;if(type==BlockType::Generator&&c.block==BlockType::Generator&&!c.generator_active){target=ci;best_score=1000.f;break;}if(c.block!=BlockType::Empty)continue;float score=0.f;if(type==BlockType::Wall){if(view.open_exits<3||!world.can_build_wall(ci))continue;uint32_t assets=0,walls=0;for(int yy=std::max(0,y-2);yy<=std::min<int>(world.height-1,y+2);++yy)for(int xx=std::max(0,x-2);xx<=std::min<int>(world.width-1,x+2);++xx){if(xx==x&&yy==y)continue;const Cell& near=world.cell(xx,yy);if(near.block==BlockType::Battery||near.block==BlockType::Generator)assets+=3;else if(near.fertility&&near.energy>=80)assets+=2;else if(near.energy>=250)++assets;if(near.block==BlockType::Wall)++walls;}if((assets<2&&walls==0&&view.nearby_enemies==0)||(view.nearby_allies==0&&view.nearby_enemies==0))continue;score=float(std::min<uint32_t>(assets,8))*3.f+float(std::min<uint32_t>(walls,2))*4.f+float(std::min<uint16_t>(view.nearby_allies,4))*2.8f+float(std::min<uint16_t>(view.nearby_enemies,2))*2.f;if(assets>=2&&view.nearby_allies)score+=5.f;if(walls&&view.nearby_allies)score+=3.f;if(view.nearest_enemy!=invalid_id){const int ex=world.pos_x[view.nearest_enemy]-view.x,ey=world.pos_y[view.nearest_enemy]-view.y;if(ex*dx[d]+ey*dy[d]>0)score+=6.f;}}else score=type==BlockType::Generator?float(c.fertility)*100.f+float(c.energy)/50.f:type==BlockType::Battery?float(view.nearby_allies)*10.f:0.f;if(score>best_score){target=ci;best_score=score;}}if(target==invalid_id)set(Action::None);else set(Action::Build,target,int32_t(type));break;}
      case 11:{uint32_t target=invalid_id;int32_t direction=1;if(view.nearest_battery_cell!=invalid_id&&view.nearest_battery_distance<=1){target=view.nearest_battery_cell;direction=view.energy<view.max_energy/2?-1:1;}else if(view.nearest_generator_cell!=invalid_id&&view.nearest_generator_distance<=1){target=view.nearest_generator_cell;direction=-1;}else{static constexpr int8_t dx[4]={0,1,0,-1},dy[4]={-1,0,1,0};for(int d=0;d<4;++d){const int x=view.x+dx[d],y=view.y+dy[d];if(!world.inside(x,y))continue;const uint32_t ci=uint32_t(y)*world.width+uint32_t(x);const Cell& c=world.cell(x,y);if(c.block==BlockType::Battery&&c.block_energy<world.parameters.battery_capacity){target=ci;break;}}}set(Action::Transfer,target,direction);break;}
      case 12:{uint32_t target=invalid_id;static constexpr int8_t dx[4]={0,1,0,-1},dy[4]={-1,0,1,0};for(int k=0;k<4;++k){const int d=(int(agent+world.tick)%4+k)%4,x=view.x+dx[d],y=view.y+dy[d];if(world.inside(x,y)){const uint32_t ci=uint32_t(y)*world.width+uint32_t(x);const Cell& c=world.cell(x,y);if(c.block==BlockType::Wall||c.obstacle_hp){target=ci;break;}}}set(target==invalid_id?Action::None:Action::Break,target);break;}
      default:set(Action::None);break;}
}

void NeatBrainMod::on_action_result(World&,uint32_t agent,uint32_t action,bool succeeded){
    if(!enabled_||agent>=fitness_.size())return;
    if(succeeded){failed_action_[agent]=0xffu;failed_streak_[agent]=0;if(action==uint32_t(Action::Move))fitness_[agent]+=0.008f;}
    else{if(failed_action_[agent]==action){if(failed_streak_[agent]<UINT8_MAX)++failed_streak_[agent];}else{failed_action_[agent]=uint8_t(action);failed_streak_[agent]=1;}if(failed_streak_[agent]>=2)fitness_[agent]-=0.015f*float(std::min<uint8_t>(4,failed_streak_[agent]));}
}

void NeatBrainMod::on_tick(World& world,uint64_t) {
    if(!enabled_)return;active_ids_.clear();
    for(Id id=0;id<world.alive.size();++id){
        if(decision_valid_[id]){fitness_[id]+=float(world.energy[id]-decision_energy_[id])*0.01f;decision_valid_[id]=0;}
        if(world.alive[id]&&offspring_parent_[id]!=invalid_id&&world.tick>=offspring_credit_tick_[id]){const uint32_t parent=offspring_parent_[id];if(parent<fitness_.size()&&world.alive[parent])fitness_[parent]+=1.f;offspring_parent_[id]=invalid_id;offspring_credit_tick_[id]=UINT64_MAX;}
        if(world.alive[id]){active_ids_.push_back(id);fitness_[id]+=0.001f;}genomes_[id].fitness=fitness_[id];
    }
    if(world.tick>0&&world.tick%evolution_period==0)evolve(world);
    maybe_cosmic_neutrino(world);
}

void NeatBrainMod::on_event(World& world,const Event& event){
    if(event.actor>=genomes_.size())return;
    if(event.type==EventType::WallBuilt){
        uint32_t assets=0,nearby_clan=0;const int cx=int(event.cell%world.width),cy=int(event.cell/world.width);
        for(int y=std::max(0,cy-3);y<=std::min<int>(world.height-1,cy+3);++y)for(int x=std::max(0,cx-3);x<=std::min<int>(world.width-1,cx+3);++x){const Cell& c=world.cell(x,y);if(c.block==BlockType::Battery||c.block==BlockType::Generator||(c.fertility&&c.energy>=80))++assets;}
        const uint32_t clan=world.clan_id[event.actor];
        for(uint32_t id=0;id<world.alive.size();++id)if(world.alive[id]&&world.clan_id[id]==clan&&id!=event.actor){const int d=std::abs(world.pos_x[id]-cx)+std::abs(world.pos_y[id]-cy);if(d<=4)++nearby_clan;}
        AgentView view{};world.fill_agent_view(event.actor,view);
        // Construction consumes real stored energy, so reward the durable local
        // option value (shelter, assets, colony members and contested frontage).
        fitness_[event.actor]+=2.55f+float(std::min<uint32_t>(assets,5))*0.14f+float(std::min<uint32_t>(nearby_clan,4))*0.16f+float(std::min<uint16_t>(view.nearby_enemies,2))*0.20f;
        for(uint32_t id=0;id<world.alive.size();++id)if(id!=event.actor&&world.alive[id]&&world.clan_id[id]==clan){const int d=std::abs(world.pos_x[id]-cx)+std::abs(world.pos_y[id]-cy);if(d<=4)fitness_[id]+=0.04f;}
    }else if(event.type==EventType::BatteryBuilt)fitness_[event.actor]+=2.15f;
    else if(event.type==EventType::GeneratorContribution)fitness_[event.actor]+=float(std::max(0,event.value))*0.006f;
    else if(event.type==EventType::GeneratorCompleted)fitness_[event.actor]+=3.0f;
    else if(event.type==EventType::Share){fitness_[event.actor]+=1.25f;if(event.subject<fitness_.size())fitness_[event.subject]+=0.25f;}
    else if(event.type==EventType::Kill)fitness_[event.actor]+=0.05f;
    else if(event.type==EventType::EnergyFlow)fitness_[event.actor]+=event.subject==1?float(std::max(0,event.value))*0.012f:0.025f;
    if(event.type!=EventType::BatteryBuilt&&event.type!=EventType::GeneratorContribution&&event.type!=EventType::GeneratorCompleted&&event.type!=EventType::WallBuilt&&event.type!=EventType::Birth&&event.type!=EventType::SpeciesCreated&&event.type!=EventType::NeatGeneration)return;
    const uint64_t hash=genomes_[event.actor].hash();
    world.record({event.tick,EventType::GenomeFingerprintLow,event.actor,species_of_[event.actor],event.cell,int32_t(uint32_t(hash))});
    world.record({event.tick,EventType::GenomeFingerprintHigh,event.actor,genomes_[event.actor].generation,event.cell,int32_t(uint32_t(hash>>32))});
}

void NeatBrainMod::maybe_cosmic_neutrino(World& world) noexcept {
    if(active_ids_.empty())return;
    // One world-level trial per tick: one subtle mutation about every 8,192 ticks.
    const uint64_t cosmic_seed=mix64(world.seed^0x4e4555545f736565ULL)^mix64(world.weight_seed+0x9e3779b97f4a7c15ULL);
    Rng rng=make_rng(rng_seed_for(cosmic_seed,uint32_t(world.tick),0x4e455554u));
    if(rng.below(8192u)!=0)return;
    const uint32_t id=active_ids_[rng.below(uint32_t(active_ids_.size()))];
    Genome& genome=genomes_[id];uint32_t enabled=0;
    for(const Connection& connection:genome.connections)enabled+=connection.enabled?1u:0u;
    if(!enabled)return;
    uint32_t selected=rng.below(enabled);Connection* target=nullptr;
    for(Connection& connection:genome.connections)if(connection.enabled&&selected--==0){target=&connection;break;}
    if(!target)return;
    const float delta=rng.signed_unit()*0.02f;target->weight=std::clamp(target->weight+delta,-3.0f,3.0f);
    const uint32_t cell=uint32_t(world.pos_y[id])*world.width+uint32_t(world.pos_x[id]);
    world.record({world.tick,EventType::CosmicNeutrino,id,invalid_id,cell,int32_t(delta*1000000.0f)});
}

void NeatBrainMod::on_death(World&,uint32_t agent){if(agent<offspring_parent_.size()){offspring_parent_[agent]=invalid_id;offspring_credit_tick_[agent]=UINT64_MAX;failed_action_[agent]=0xffu;failed_streak_[agent]=0;}}

void NeatBrainMod::on_birth(World& world,uint32_t child,uint32_t parent_a,uint32_t parent_b) {
    if(!enabled_||child>=genomes_.size()||genomes_.empty())return;
    const uint32_t pa=uint32_t(std::min<size_t>(parent_a,genomes_.size()-1)),pb=uint32_t(std::min<size_t>(parent_b,genomes_.size()-1));
    Rng rng=make_rng(rng_seed_for(world.weight_seed,child,uint32_t(world.tick+generation_)));Genome& output=genomes_[child];
    if(genomes_[pa].valid()&&genomes_[pb].valid())crossover_into(genomes_[pa],genomes_[pb],output,rng);else copy_genome(genomes_[pa],output);
    mutate(output,rng,next_node_,next_innovation_);output.generation=std::max(genomes_[pa].generation,genomes_[pb].generation)+1;output.fitness=0.f;output.species=species_of_[pa];
    fitness_[child]=0.f;species_of_[child]=species_of_[pa];last_action_[child]=uint8_t(behavior_count-1);previous_x_[child]=previous_y_[child]=-1;stuck_ticks_[child]=0;failed_action_[child]=0xffu;failed_streak_[child]=0;recent_cursor_[child]=0;std::fill(recent_cells_.begin()+size_t(child)*visit_history_size,recent_cells_.begin()+(size_t(child)+1)*visit_history_size,invalid_id);offspring_parent_[child]=parent_a;offspring_credit_tick_[child]=world.tick+80;
    std::fill(action_histograms_.begin()+size_t(child)*behavior_count,action_histograms_.begin()+(size_t(child)+1)*behavior_count,0);
}

void NeatBrainMod::evolve(World& world) {
    active_ids_.clear();for(Id id=0;id<world.alive.size();++id)if(world.alive[id])active_ids_.push_back(id);if(active_ids_.size()<2)return;
    std::sort(active_ids_.begin(),active_ids_.end(),[&](Id a,Id b){return fitness_[a]!=fitness_[b]?fitness_[a]>fitness_[b]:a<b;});
    representative_ids_.clear();cluster_species_ids_.clear();std::fill(species_sizes_.begin(),species_sizes_.end(),0);
    // Cluster by genome distance, but retain a lineage ID from the fittest
    // representative. A split creates a new lineage; a merge emits extinction.
    for(Id id:active_ids_){
        uint32_t group=UINT32_MAX;
        for(size_t r=0;r<representative_ids_.size();++r)
            if(compatibility(genomes_[id],genomes_[representative_ids_[r]])<compatibility_threshold){group=uint32_t(r);break;}
        if(group==UINT32_MAX){
            group=uint32_t(representative_ids_.size());representative_ids_.push_back(id);
            uint32_t lineage=species_of_[id];
            if(!lineage||std::find(cluster_species_ids_.begin(),cluster_species_ids_.end(),lineage)!=cluster_species_ids_.end()){lineage=next_species_lineage_++;cluster_species_ids_.push_back(lineage);world.record({world.tick,EventType::SpeciesCreated,id,lineage,group,int32_t(generation_)});}
            else cluster_species_ids_.push_back(lineage);
        }
        species_group_of_[id]=group;species_of_[id]=cluster_species_ids_[group];genomes_[id].species=species_of_[id];++species_sizes_[group];
    }
    active_species_count_=uint32_t(representative_ids_.size());species_next_=next_species_lineage_;
    for(size_t old_index=0;old_index<previous_species_ids_.size();++old_index){const uint32_t old=previous_species_ids_[old_index];
        if(std::find(cluster_species_ids_.begin(),cluster_species_ids_.end(),old)==cluster_species_ids_.end()){
            const uint32_t founder=old_index<previous_species_representatives_.size()?previous_species_representatives_[old_index]:representative_ids_.front();
            world.record({world.tick,EventType::SpeciesExtinction,founder,old,active_species_count_,int32_t(generation_)});
        }
    }
    previous_species_ids_.assign(cluster_species_ids_.begin(),cluster_species_ids_.end());
    previous_species_representatives_.assign(representative_ids_.begin(),representative_ids_.end());
    uint32_t largest=0;for(size_t s=0;s<active_species_count_;++s)largest=std::max(largest,species_sizes_[s]);
    world.record({world.tick,EventType::NeatGeneration,representative_ids_.front(),active_species_count_,largest,int32_t(generation_)});

    size_t cursor=0;
    for(size_t s=0;s<active_species_count_;++s){species_offsets_[s]=uint32_t(cursor);species_cursor_[s]=uint32_t(cursor);cursor+=species_sizes_[s];}
    species_offsets_[active_species_count_]=uint32_t(cursor);
    for(Id id:active_ids_){const uint32_t group=species_group_of_[id];species_members_[species_cursor_[group]++]=id;}

    Rng rng=make_rng(rng_seed_for(world.weight_seed,uint32_t(world.tick),generation_));size_t out=0;
    for(size_t s=0;s<active_species_count_;++s){
        const size_t first=species_offsets_[s],count=species_sizes_[s];
        const Id champion=species_members_[first];copy_genome(genomes_[champion],offspring_[out++]);offspring_[out-1].species=cluster_species_ids_[s];
        const size_t parent_pool=std::max<size_t>(1,(count+1)/2);
        auto tournament=[&](){Id best=species_members_[first+rng.below(uint32_t(parent_pool))];for(int k=0;k<2;++k){Id c=species_members_[first+rng.below(uint32_t(parent_pool))];if(fitness_[c]>fitness_[best]||(fitness_[c]==fitness_[best]&&c<best))best=c;}return best;};
        for(size_t member=1;member<count;++member){const Id a=tournament(),b=tournament();Genome& child=offspring_[out++];crossover_into(genomes_[a],genomes_[b],child,rng);mutate(child,rng,next_node_,next_innovation_);child.generation=std::max(genomes_[a].generation,genomes_[b].generation)+1;child.fitness=0.f;child.species=cluster_species_ids_[s];}
    }
    for(size_t i=0;i<cursor;++i){const Id id=species_members_[i];copy_genome(offspring_[i],genomes_[id]);fitness_[id]=0.f;std::fill(action_histograms_.begin()+size_t(id)*behavior_count,action_histograms_.begin()+(size_t(id)+1)*behavior_count,0);}
    ++generation_;
}

const char* NeatBrainMod::action_name(uint8_t action) noexcept {
    static constexpr const char* names[behavior_count]={"move_n","move_e","move_s","move_w","harvest","attack","share","divide","build_wall","build_battery","build_generator","transfer","break","idle"};return action<behavior_count?names[action]:"unknown";
}
void NeatBrainMod::inspect_agent(const World& world,uint32_t agent,std::ostream& out) const {
    if(agent>=genomes_.size()){out<<"brain=none";return;}const Genome& g=genomes_[agent];
    out<<"brain_action="<<action_name(last_action_[agent])<<" genome="<<g.hash()<<" generation="<<g.generation<<" species="<<species_of_[agent]<<" fitness="<<fitness_[agent]<<" clan="<<world.clan_id[agent]
       <<" energy="<<(agent<world.energy.size()?world.energy[agent]:0)<<" hp="<<(agent<world.hp.size()?world.hp[agent]:0)<<" pos=("<<(agent<world.pos_x.size()?world.pos_x[agent]:0)<<','<<(agent<world.pos_y.size()?world.pos_y[agent]:0)<<") gestation="<<(agent<world.gestation_timer.size()?world.gestation_timer[agent]:0);
}
void NeatBrainMod::log_summary(std::ostream& out) const {
    if(!enabled_)return;out<<"NEAT generation="<<generation_<<" alive="<<active_ids_.size()<<" species="<<species_count()<<" genomes="<<genomes_.size()<<" actions";
    for(size_t i=0;i<action_counts_.size();++i)out<<' '<<action_name(uint8_t(i))<<'='<<action_counts_[i];
    uint64_t diversity=0;float best=-std::numeric_limits<float>::infinity();uint32_t best_id=invalid_id;for(size_t id=0;id<genomes_.size();++id)if(genomes_[id].valid()){diversity^=mix64(genomes_[id].hash());if(fitness_[id]>best){best=fitness_[id];best_id=uint32_t(id);}}
    out<<" diversity="<<diversity<<" top="<<best_id<<':'<<best<<'\n';
    out<<"species_roles id alive move harvest attack share build transfer idle\n";
    for(uint32_t species=1;species<next_species_lineage_;++species){uint64_t members=0,moves=0,harvest=0,attack=0,share=0,build=0,transfer=0,idle=0;
        for(uint32_t id:active_ids_)if(id<species_of_.size()&&species_of_[id]==species){++members;const size_t base=size_t(id)*behavior_count;moves+=action_histograms_[base]+action_histograms_[base+1]+action_histograms_[base+2]+action_histograms_[base+3];harvest+=action_histograms_[base+4];attack+=action_histograms_[base+5];share+=action_histograms_[base+6];build+=action_histograms_[base+8]+action_histograms_[base+9]+action_histograms_[base+10];transfer+=action_histograms_[base+11];idle+=action_histograms_[base+13];}
        if(members)out<<"species_role "<<species<<' '<<members<<' '<<moves<<' '<<harvest<<' '<<attack<<' '<<share<<' '<<build<<' '<<transfer<<' '<<idle<<'\n';
    }
}
void NeatBrainMod::write_web_snapshot(const World& world,std::ostream& out) const {
    out << "{\"enabled\":" << (enabled_?"true":"false") << ",\"generation\":" << generation_
        << ",\"species_count\":" << species_count() << ",\"agents\":[";
    if(enabled_){bool first=true;for(size_t i=0;i<genomes_.size();++i){
        if(!world.alive[i]&&world.birth_tick[i]==UINT64_MAX)continue;
        if(!first)out<<',';first=false;const Genome& g=genomes_[i];
        const uint64_t born=world.birth_tick[i];const uint64_t age=born==UINT64_MAX?world.tick:(world.tick>=born?world.tick-born:0);
        out << "{\"id\":" << i << ",\"gen\":" << g.generation << ",\"species\":" << species_of_[i]
            << ",\"fitness\":" << std::setprecision(8) << fitness_[i] << ",\"action\":" << unsigned(last_action_[i])
            << ",\"clan\":" << world.clan_id[i] << ",\"alive\":" << (world.alive[i]?"true":"false")
            << ",\"age\":" << age << ",\"born\":" << (born==UINT64_MAX?0:born) << '}';
    }}
    out << "]}";
}

void NeatBrainMod::write_web_agent_json(const World& world,uint32_t agent,std::ostream& out) const {
    if(!enabled_||agent>=genomes_.size()){out<<"{}";return;}
    uint32_t parent_a=invalid_id,parent_b=invalid_id,offspring=0;
    const uint64_t born=world.birth_tick[agent];
    if(born!=UINT64_MAX){
        for(size_t i=0;i<world.chronicle.size();++i){const Event& e=world.chronicle.at(i);
            if(e.type==EventType::Birth&&e.actor==agent&&e.tick==born){parent_a=e.subject;parent_b=uint32_t(e.value);break;}
        }
        for(size_t i=0;i<world.chronicle.size();++i){const Event& e=world.chronicle.at(i);
            if(e.type==EventType::Birth&&e.tick>=born&&(e.subject==agent||uint32_t(e.value)==agent))++offspring;
        }
    }
    const Genome& genome=genomes_[agent];
    out<<"{\"generation\":"<<genome.generation<<",\"species\":"<<species_of_[agent]
       <<",\"fitness\":"<<std::setprecision(8)<<fitness_[agent]<<",\"genome_hash\":\""<<genome.hash()
       <<"\",\"action\":\""<<action_name(last_action_[agent])<<"\",\"born\":"<<(born==UINT64_MAX?0:born)
       <<",\"age\":"<<(born==UINT64_MAX?world.tick:(world.tick>=born?world.tick-born:0))
       <<",\"parents\":[";
    if(parent_a!=invalid_id)out<<parent_a;else out<<"null";
    out<<',';if(parent_b!=invalid_id)out<<parent_b;else out<<"null";
    out<<"],\"offspring\":"<<offspring<<'}';
}

uint64_t NeatBrainMod::state_hash() const noexcept {
    if(!enabled_)return 0;uint64_t h=mix64(0x6e6561745f627261ULL^next_node_^uint64_t(next_innovation_)<<16^uint64_t(generation_)<<32^species_next_^uint64_t(active_species_count_)<<16^uint64_t(next_species_lineage_)<<40);
    for(size_t i=0;i<genomes_.size();++i){h=mix64(h^genomes_[i].hash()^std::bit_cast<uint32_t>(fitness_[i])^uint64_t(species_of_[i])<<32^last_action_[i]^uint64_t(genomes_[i].generation)<<40^offspring_parent_[i]^offspring_credit_tick_[i]^uint64_t(uint32_t(previous_x_[i]))<<6^uint64_t(uint32_t(previous_y_[i]))<<22^uint64_t(stuck_ticks_[i])<<48^uint64_t(failed_action_[i])<<8^uint64_t(failed_streak_[i])<<56^uint64_t(recent_cursor_[i])<<16);for(size_t a=0;a<behavior_count;++a)h=mix64(h^action_histograms_[i*behavior_count+a]);for(size_t a=0;a<visit_history_size;++a)h=mix64(h^recent_cells_[i*visit_history_size+a]^(uint64_t(a)<<48));}
    for(size_t i=0;i<previous_species_ids_.size();++i)h=mix64(h^previous_species_ids_[i]^(uint64_t(i)<<32)^(i<previous_species_representatives_.size()?uint64_t(previous_species_representatives_[i])<<16:0));
    for(uint64_t n:action_counts_)h=mix64(h^n);return h;
}
void NeatBrainMod::save_state(std::ostream& out) const {
    out<<"NEAT9 "<<(enabled_?1:0)<<' '<<next_node_<<' '<<next_innovation_<<' '<<species_next_<<' '<<generation_<<' '<<active_species_count_<<' '<<next_species_lineage_<<' '<<previous_species_ids_.size()<<' '<<genomes_.size()<<'\n'<<std::setprecision(9);
    for(size_t i=0;i<previous_species_ids_.size();++i)out<<previous_species_ids_[i]<<' '<<(i<previous_species_representatives_.size()?previous_species_representatives_[i]:invalid_id)<<' ';out<<'\n';if(!enabled_)return;
    for(size_t i=0;i<genomes_.size();++i){const Genome& g=genomes_[i];out<<g.generation<<' '<<g.species<<' '<<g.fitness<<' '<<fitness_[i]<<' '<<species_of_[i]<<' '<<unsigned(last_action_[i])<<' '<<previous_x_[i]<<' '<<previous_y_[i]<<' '<<stuck_ticks_[i]<<' '<<g.nodes.size()<<' '<<g.connections.size()<<'\n';for(const Node& n:g.nodes)out<<n.id<<' '<<unsigned(n.type)<<' ';out<<'\n';for(const Connection& c:g.connections)out<<c.from<<' '<<c.to<<' '<<c.weight<<' '<<c.innovation<<' '<<(c.enabled?1:0)<<' ';out<<'\n';for(size_t a=0;a<behavior_count;++a)out<<action_histograms_[i*behavior_count+a]<<' ';out<<'\n';out<<unsigned(failed_action_[i])<<' '<<unsigned(failed_streak_[i])<<' '<<unsigned(recent_cursor_[i])<<' ';for(size_t a=0;a<visit_history_size;++a)out<<recent_cells_[i*visit_history_size+a]<<' ';out<<'\n';}
    for(uint64_t n:action_counts_)out<<n<<' ';out<<'\n';out<<"LINEAGE\n";for(size_t i=0;i<offspring_parent_.size();++i)out<<offspring_parent_[i]<<' '<<offspring_credit_tick_[i]<<'\n';
}
bool NeatBrainMod::load_state(std::istream& in) {
    std::string tag;unsigned enabled=0;size_t population=0,previous_count=0;bool modern=false,has_spatial=false;
    if(!(in>>tag)||(tag!="NEAT6"&&tag!="NEAT7"&&tag!="NEAT8"&&tag!="NEAT9"))return false;
    modern=tag!="NEAT6";has_spatial=tag=="NEAT8"||tag=="NEAT9";const bool has_long_history=tag=="NEAT9";
    if(modern){if(!(in>>enabled>>next_node_>>next_innovation_>>species_next_>>generation_>>active_species_count_>>next_species_lineage_>>previous_count>>population))return false;}
    else{if(!(in>>enabled>>next_node_>>next_innovation_>>species_next_>>generation_>>population))return false;active_species_count_=0;next_species_lineage_=species_next_;}
    if(enabled>1||population!=genomes_.size()||next_node_>max_genome_nodes||generation_>1000000||previous_count>genomes_.size())return false;
    previous_species_ids_.clear();previous_species_representatives_.clear();
    for(size_t i=0;i<previous_count;++i){uint32_t species,founder;if(!(in>>species>>founder)||!species||founder>=genomes_.size())return false;previous_species_ids_.push_back(species);previous_species_representatives_.push_back(founder);}
    enabled_=enabled!=0;if(!enabled_)return true;
    for(size_t i=0;i<population;++i){
        Genome& g=genomes_[i];unsigned action;size_t nodes,connections;
        if(!(in>>g.generation>>g.species>>g.fitness>>fitness_[i]>>species_of_[i]>>action>>previous_x_[i]>>previous_y_[i]>>stuck_ticks_[i]>>nodes>>connections)||action>=behavior_count||nodes<(has_spatial?first_hidden_node:(first_hidden_node-8))||nodes>g.nodes.capacity()||connections>g.connections.capacity())return false;
        g.nodes.resize(nodes);g.connections.resize(connections);last_action_[i]=uint8_t(action);
        for(Node& n:g.nodes){unsigned type;if(!(in>>n.id>>type)||type>3)return false;n.type=NodeType(type);}
        for(Connection& c:g.connections){unsigned on;if(!(in>>c.from>>c.to>>c.weight>>c.innovation>>on)||on>1)return false;c.enabled=on!=0;}
        for(size_t a=0;a<behavior_count;++a)if(!(in>>action_histograms_[i*behavior_count+a]))return false;
        if(has_spatial){
            unsigned failed,streak,cursor;const size_t saved_history=has_long_history?visit_history_size:8;
            if(!(in>>failed>>streak>>cursor)||failed>255||streak>255||cursor>=saved_history)return false;
            failed_action_[i]=uint8_t(failed);failed_streak_[i]=uint8_t(streak);
            auto history=recent_cells_.begin()+i*visit_history_size;std::fill(history,history+visit_history_size,invalid_id);
            if(has_long_history){recent_cursor_[i]=uint8_t(cursor);for(size_t a=0;a<visit_history_size;++a)if(!(in>>history[a]))return false;}
            else{
                // NEAT8 stored an eight-slot ring. Rebase it to the tail of the
                // longer ring so recency ordering remains identical after load.
                recent_cursor_[i]=uint8_t(visit_history_size-8+cursor);
                for(size_t a=0;a<8;++a){uint32_t cell;if(!(in>>cell))return false;history[visit_history_size-8+a]=cell;}
            }
        }else{failed_action_[i]=0xffu;failed_streak_[i]=0;recent_cursor_[i]=0;std::fill(recent_cells_.begin()+i*visit_history_size,recent_cells_.begin()+(i+1)*visit_history_size,invalid_id);}
        if(!has_spatial){
            // NEAT6/7 genomes used 32 sensors. Insert eight new input nodes
            // before bias/output nodes and shift every downstream node ID.
            const size_t old_nodes=g.nodes.size();if(old_nodes+8>g.nodes.capacity())return false;
            g.nodes.resize(old_nodes+8);
            for(size_t n=old_nodes;n>32;--n){g.nodes[n+7]=g.nodes[n-1];g.nodes[n+7].id=uint32_t(n+7);}
            for(uint32_t n=32;n<40;++n)g.nodes[n]={n,NodeType::Input};
            for(Connection& c:g.connections){if(c.from>=32)c.from+=8;if(c.to>=32)c.to+=8;}
            sort_connections(g);
        }
        if(!g.valid())return false;
    }
    if(!has_spatial&&next_node_>=first_hidden_node-8)next_node_+=8;
    for(uint64_t& n:action_counts_)if(!(in>>n))return false;std::string lineage;if(!(in>>lineage)||lineage!="LINEAGE")return false;for(size_t i=0;i<offspring_parent_.size();++i)if(!(in>>offspring_parent_[i]>>offspring_credit_tick_[i])||(offspring_parent_[i]!=invalid_id&&offspring_parent_[i]>=population))return false;return true;
}

} // namespace neat
} // namespace sim

extern "C" sim::Mod* sim_create_mod_v1(){return new sim::neat::NeatBrainMod();}
extern "C" void sim_destroy_mod_v1(sim::Mod* mod){delete mod;}
