# neat_brain — F8 intent mod

A deterministic NEAT (neuro-evolution of augmenting topologies) brain that drives
agent decisions through the F8 intent API instead of the engine's utility AI.

## Opt-in

The mod is discovered and loaded like every other native mod, but it is **inert
by default**: it only supplies intents when the world enabled mod intents before
attachment.

```
./build/simplat 7 300 --batch 200 --neat
```

Without `--neat` the macro simulation is byte-identical to F7 (same seeds, same
ASCII, same snapshot except the v8 header token).

## What it does

* Inputs (16): energy, clay/brick/stone, food/ore/timber/herbs, tool tier,
  faith one-hot (grove/river/hearth), devotion, doubt, in-city, travelling.
* Outputs (7): gather clay, gather stone, fire brick, build, preach, rest, and
  "no intent" (fall through to the engine AI).
* Rewards: `StructureCompleted +4`, `BrickFired +2`, `StoneGathered/ClayGathered
  +1.5`, `Dialogue +1`, `Starvation −4`, `Conflict/Theft −3`, `Death −2`, plus a
  small low-energy penalty. Rewards are read from `World::events_since`.
* Evolution every 360 ticks: elites 1, survival 40%, tournament 3, crossover +
  mutation (weight perturb 0.8/±0.5, add-node 0.03, add-link 0.05, weights in
  ±4), speciation by compatibility distance ≤ 3.0.

## Determinism

All randomness is splitmix64 seeded by `(world seed, agent id, generation)`.
No `std::random_device`, no hash-ordered containers, evolution sorts by
`(fitness desc, id asc)`. Snapshot `state_hash()` folds the population, so a
loaded world replays identically.

## Persistence

`save_state`/`load_state` write one `NEAT1` line plus, when enabled, the
population's genomes (9 significant digits). They are written inside the v8
`MODS` section of the snapshot; a missing/mismatched mod name fails the load
with a named error.

## Tests

`tests/neat_test.cpp` (registered as `simplat_neat_test`) covers genome
determinism, mutation/crossover validity, speciation, forward-pass bounds,
intent dispatch gates (including the zero-allocation hot path) and snapshot
round-trip.
