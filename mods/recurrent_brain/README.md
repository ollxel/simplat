# Recurrent brain module

Loaded with `--brain`, this module gives every live agent a compact fixed-topology recurrent controller. It is not NEAT: there are no species, compatibility thresholds, population-wide fitness scores, generational wipes, champions, action rewards, or controller-side movement/harvest overrides. The engine is the sole source of selection: agents that acquire energy, survive, and successfully divide pass their weights to offspring; agents that fail to acquire energy die and leave no descendants.

## Controller

The controller has 28 normalized sensory inputs, 8 recurrent hidden state floats, and 8 outputs: four cardinal moves, harvest, attack, share, and idle. The input vector includes energy/health, local and cardinal neighbour resources, passability/occupancy, gestation and birth cooldown, nearby-agent density/distance, nearest visible resource-patch direction, range and energy, the last action result, adjacent-agent presence, and nearest-patch amount/direction/distance. The network updates its hidden state every tick and chooses the largest output. It does not inspect `clan_id`, and its output set contains no wall, battery, generator, transfer, or break action.

The fixed topology has 352 possible weighted connections. Only enabled connections with magnitude at least 0.15 participate in inference or incur compute cost. Each active connection costs 0.002 energy per controller tick; fractional costs are accumulated in a per-agent remainder. Gaussian mutations are applied to an inherited parent's weights on successful reproduction. Mutation and inference use explicit seed-derived PRNG state; no standard-library distribution state or nondeterministic randomness is involved.

## Economy and selection

Harvesting is local: the current or one cardinally adjacent tile only. Cells regrow slowly (64 ticks by default), movement has a real energy cost and invalid attempted actions debit 0.25 energy on average through a persisted fractional accumulator, and controller connections are paid every tick. Division begins automatically when an individual reaches the configured energy threshold; the parent transfers half its current energy into gestation and the child receives that escrow only on birth. The controller has no divide output to waste on invalid repeated attempts. There is no global carrying-capacity birth gate. Kin labels are lineage/display metadata only: they do not grant attack immunity, special sharing, or reduced upkeep.

Passive generator output is disabled by default. Structure quotas and scripted wall-building incentives are not used by this brain; the current controller action set deliberately concentrates on foraging, movement, local conflict, sharing, reproduction, and idle.

## Persistence and diagnostics

Failed non-idle actions accrue a fractional 0.25-energy penalty, carried in each agent's snapshot state. The module snapshot tag is `RNN4` and contains the weights, connection mask, recurrent state, compute remainder, last action and last result. `inspect` and `/api/inspect` expose the active action, connection count, weight/state hash and lineage label. `brain` in the CLI reports controller mode, aggregate action counts and mean active connections.

`ctest --test-dir build --output-on-failure` includes `simplat_recurrent_test`, which checks mutation inheritance, recurrent-state persistence, deterministic replay, zero allocations within `tick()`, energy billing, zero-output extinction, and paired-seed evolved-vs-random ablation.
