# Project status

Last reviewed: 2026-12-13

## Current architecture

`simplat` is a deterministic C++20 artificial-life grid simulation. Cells are row-major; agent state is stored in fixed-size SoA arrays. A sorted, pre-reserved live-slot index means tick traversal scales with living population rather than scanning unused SoA headroom. The occupancy map and shuffled action-order buffer are preallocated. `spawn()` inserts the newborn into occupancy immediately, while the copied per-tick action order prevents a newborn from acting before its first full tick. A hash-driven Fisher–Yates permutation resolves conflicts without persistent low-ID priority.

The optional `mods/recurrent_brain` module is a compact fixed-topology recurrent neural controller, not NEAT. It has 28 sensory inputs, 8 recurrent hidden floats, and 8 outputs (four moves, harvest, attack, share, idle), with 352 possible weighted connections. Enabled non-negligible connections cost 0.002 energy per controller tick; fractional compute cost is carried per agent. Successful offspring inherit parental weights and receive deterministic Gaussian mutations. There are no species, compatibility thresholds, global fitness scores, champion retention, generational wipes, hand-authored action bonuses, or controller-side movement/harvest overrides.

The engine checks each individual's actual energy after action costs. At the 2,400-energy default threshold, the parent automatically escrows half its current energy through gestation; a newborn receives that energy only when it is placed. This is an individual life-cycle transition, not a neural reward or population-wide quota. Zero-output brains have no action stream and go extinct under normal upkeep; the random-weight ablation creates new independent random descendants rather than inheriting the parent's successful weights.

Harvesting is restricted to the current tile or one cardinal neighbor, and natural regrowth defaults to 64 ticks. Movement costs energy; failed non-idle actions accrue 0.25 energy per attempt in a persisted per-agent fractional accumulator, debiting one whole unit after four failures. Clan IDs remain inherited lineage/display labels only: they are not controller inputs and grant no attack immunity, special sharing, or metabolism discount. Passive generator output is zero by default; structure map-area and spacing quotas are removed. The recurrent action set currently parks construction, transfer and breaking until their real energy economics can be demonstrated.

## Persistence and diagnostics

World snapshots use `SIMPLAT2D 14`; readers retain compatibility with versions 1–13. The obsolete rolling ecology window and population-cap marker no longer exist in current world state. Snapshot state includes the energy ledger, pending child-energy escrow, fractional failed-action remainder, event history and module data. The recurrent controller snapshot tag is `RNN4` and stores weights, recurrent floats, enabled-edge mask, compute remainder, last action/result and counters. Each agent's fractional failed-action remainder is stored in the `SIMPLAT2D 14` row and participates in the state hash.

`--forensics` and `--forensics-ticks N` capture the event/action timeline and reconcile opening energy, sources, sinks and closing stocks. `--trace-agent ID` selects an individual trace; `--trace-limit N` bounds its output. The event ring is expanded before a forensic run, never during `tick()`. The CLI ecology sweep ranks only final living population, then the energy retained by living agents; it does not reward particular action counts.

## Web security

The React/Vite Observatory is served by the C++ process on loopback. `Host` must be a permitted loopback authority and POST `Origin` must exactly match it. `/api/command` rejects arbitrary `save PATH` and `load PATH`; snapshot controls use a fixed filename. `step` and `run` are strictly parsed and capped at 32 ticks per request. Request sizes and receive/send timeouts are bounded.

## Verification

Release build command:

```sh
cmake -S . -B /tmp/simplat-principles-build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build /tmp/simplat-principles-build --parallel 4
ctest --test-dir /tmp/simplat-principles-build --output-on-failure
```

All three CTest cases passed in the final Release run:

- `simplat_smoke`: deterministic action arbitration, local-only harvesting, paid invalid actions, non-kin sharing, equal combat rules across lineage labels, energy-funded birth, immediate newborn occupancy, quota-free placement and no passive generator printing.
- `simplat_recurrent_test`: inherited Gaussian mutation, independent random offspring, recurrent-state persistence, deterministic replay, explicit compute/failure energy billing, zero allocations during tick, zero-output extinction, and paired evolved-vs-random ablation.
- `simplat_web_security_test`: exact loopback Host/Origin checks and bounded decimal run/step arguments.

### Paired recurrent ablation

The acceptance fixture uses 48 founders on a 96×96 world, 8-tick natural regeneration, 8-tick baseline metabolism, a 2,400-energy division threshold, and a 4,000-tick horizon. It compares inherited-plus-mutated descendants against independently randomized descendants under identical parameters and each of eight matched seeds (1–8). Current Release totals:

| Metric | Inherited + mutated | Independent random |
|---|---:|---:|
| Living agents summed over 8 seeds | 390 | 112 |
| Live-agent energy summed over 8 seeds | 568,941 | 91,221 |
| Birth energy issued summed over 8 seeds | 642,931 | 201,542 |
Each metric was won by the inherited/mutated controller in 5 of the 8 matched comparisons. Acceptance requires at least five paired wins in both population and energy, plus at least a 1.5× aggregate advantage in each metric. The measured ratios were approximately 3.48× for living population and 6.24× for live-agent energy. The zero-output control on the default scarce configuration (seed 17, 24 agents, 64×64, 6,000 ticks) reaches extinction with zero harvested energy and no birth energy issued. The default 64×64, 24-founder world is nevertheless still fragile: at 10,000 ticks, seeds 17/42/91 retained 1/0/0 agents respectively. A higher-density demo run (600 founders, 120×120, seed 42) retained 5 agents at 5,000 ticks. All these ledgers reconciled to zero residual with no dropped events. The paired ablation demonstrates an evolved-vs-random selection signal in a controlled, resource-regenerating fixture; it does not yet demonstrate reliable persistence in the default ecology.

The Release benchmark measured 0.2251–0.2285 ms/tick for 5,000 agents over 2,000 ticks, with identical replay hashes. A separate Release build with `-Wall -Wextra -Wpedantic -Werror=misleading-indentation` completed with no warnings. This benchmark uses the engine without the optional brain module. Web production assets compiled through CMake; the HTTP API was also manually smoke-tested with same-origin, missing/mismatched Origin, invalid Host, over-budget run and blocked save-path requests. No automated browser interaction test was run.

## Remaining work

The controller has not regained wall, battery, generator, transfer or break outputs. Those should return only when they demonstrate energy-balanced utility in a separate ablation, without quotas or scripted incentives. The eight-seed acceptance panel is a useful gate, not proof of global optimality; widen it when changing mutation rates, compute price, sensor topology or ecology.
