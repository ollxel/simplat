# Simulation architecture

## State, memory, and determinism

The world uses row-major cells (`y * width + x`) and fixed-size structure-of-arrays (SoA) agent vectors. All agent arrays, the occupancy map, the per-tick action-order buffer, and the event ring are allocated before stepping. The SoA pool reserves headroom for births; it is a storage bound and is not consulted as an ecological carrying capacity. A full pool can prevent a new slot from being allocated, but there is no population-derived birth quota.

Terrain generation, reproduction mutations, and action arbitration are seed-derived. The action resolver shuffles the current live-agent order with a deterministic seed/tick hash-driven Fisher–Yates permutation before applying actions, avoiding the persistent ascending-ID advantage in linear time. Newborn occupancy is written immediately during `spawn()`, so subsequent actions in the same tick see the child. State hashes and snapshots include controller state, pending offspring energy, event history, and the energy ledger.

## Tick phases

1. Rebuild cell occupancy from the live SoA slots.
2. Ask intent-producing modules for decisions. The recurrent module updates each agent's hidden state but does not mutate the world.
3. Copy the sorted active-slot index into the preallocated action-order buffer, then shuffle it with deterministic hash-driven Fisher–Yates arbitration.
4. Charge baseline upkeep and per-connection controller compute cost, then resolve actions in a deterministic hash-driven shuffled order. Failed non-idle actions accrue a 0.25-energy penalty with a per-agent fractional remainder, so repeated failed attempts have a real but gradual energy cost.
5. Advance gestation and emit births/deaths. A successful division has already escrowed real parent energy; the newborn receives that escrow on birth.
6. Regenerate fertile cells, update the cumulative energy ledger, call module tick hooks, and increment the tick.

Tick-side vectors are preallocated. `simplat_recurrent_test` overrides global `new`/`new[]` and asserts zero allocations during simulation stepping and recurrent action selection.

## Resources, actions, and selection

Natural nutrients regrow on a 64-tick default interval. Harvesting transfers energy only from the current cell or a cardinally adjacent tile. Movement, combat, construction, baseline upkeep, failed actions, and neural computation have real costs. An invalid action is not repaired by a controller-side fallback; it fails and accrues a 0.25-energy penalty through a per-agent fractional accumulator, debiting one whole unit after four failures. Passive generator output is disabled; only paid construction and explicit deposits can put energy into structures.

Division is controlled by an individual energy threshold (default 2,400), not a global carrying-capacity estimate. The parent transfers half its current energy into an escrow that is paid out to the child after gestation. If gestation fails or a child cannot be placed, the escrow is recorded as failed birth energy. This makes high-cost or low-surplus reproduction self-limiting through the same economy that governs survival.

The `clan_id` vector remains for inherited lineage/display attribution, but it does not affect the controller's inputs, movement, sharing eligibility, attack eligibility, or upkeep. The recurrent controller cannot query it. Any cooperation must arise through visible local state and successful local interactions; no kin-oracle privileges are applied by the engine.

Wall, battery, and generator construction remain engine actions for explicit intents, but their map-area and spacing quotas have been removed. The recurrent output set currently does not include construction, transfer, or break; it focuses on movement, harvest, attack, share, and idle while the core energy-selection loop is being validated. Wall placement still checks that a directly adjacent agent retains safe exits; this is a local movement-safety invariant, not a construction quota.

## Recurrent brain and inheritance

The optional `sim.recurrent_brain` module has 28 normalized inputs, 8 recurrent hidden state floats, and 8 outputs: four cardinal moves, harvest, attack, share, and idle. Its inputs describe energy and health, local/cardinal resources, passability and occupancy, gestation/cooldowns, local agent density/distance, last action result, adjacent-agent presence, and a visible nearest-resource-patch vector (amount, direction, and distance). The network updates its hidden state on every controller tick and selects the output with the largest activation. There are no hardcoded movement/hunger/BFS/revisit overrides, action-availability masks, hand-authored action bonuses, or population-wide fitness calculations.

The fixed topology has 352 possible weighted connections. Only enabled connections with magnitude at least 0.15 participate in inference and are charged. Every active edge costs 0.002 energy per controller tick; fractional costs accumulate in a per-agent remainder. On a successful birth, the child inherits the parent's weights and receives sparse Gaussian (Box-Muller) mutations. A random-weight ablation mode instead initializes an independent brain on each birth; a zero-output mode provides the extinction control. There is no generational overwrite, species clustering, compatibility threshold, or champion mechanism.

## Persistence and diagnostics

World snapshots use `SIMPLAT2D 14`; versions 1–13 remain readable. The obsolete rolling ecology window used by the retired population-cap policy is no longer serialized. The new schema persists the pending energy escrow for gestating offspring and the per-agent fractional failed-action remainder, while the ledger contains explicit neural-compute and failed-action sinks. The recurrent module state tag is `RNN4` and stores weights, recurrent floats, enabled-edge mask, compute remainder, last action/result, and controller counters. The module snapshot order is still validated when loading.

The CLI's `--forensics` and `--forensics-ticks N` modes report energy source/sink reconciliation, action events, births/deaths, construction, lineage labels, behavior leaders, and per-agent traces. The `brain` command reports controller mode, action histogram, and mean active connections. No species, genome-fitness, or generation diagnostics are emitted for the recurrent model.

## Web observatory and request security

`--web [PORT]` serves the React/Vite client from a C++ POSIX server bound to `127.0.0.1`. `/api/frame` streams a compact `SPF1` world frame. `/api/inspect?id=N` returns vitals and recurrent-controller information only for the selected agent. The C++ world remains the only simulation authority.

Every request must have a loopback `Host` matching the configured port. POST requests require a matching loopback `Origin`; cross-alias, cross-port, HTTPS, and external origins are rejected. Request lines, headers, body length, and socket timeouts are bounded. `/api/command` no longer accepts user-supplied save/load paths, and its `step`/`run` operations are capped at 32 ticks per request. Snapshot controls use the fixed `simplat-web.snapshot` filename in the server working directory.

## TUI

`--tui` (also `--gui`) opens the ANSI viewport. Clan/lineage labels are visual metadata only. Space/P pauses, N advances one tick, brackets control speed, WASD pans, arrows/HJKL move selection, +/- zoom, and `:` opens the CLI command prompt. The terminal state is restored on exit.
