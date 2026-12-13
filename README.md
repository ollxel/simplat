# simplat

Deterministic C++20 artificial life on a two-dimensional grid. A fixed-size structure-of-arrays (SoA) engine owns movement, local resource exchange, combat, reproduction, and the energy ledger. Optional recurrent neural controllers are loaded with `--brain`; their weights are inherited and mutated only when an agent successfully reproduces. There are no population-wide fitness scores, species buckets, generational wipes, action reward bonuses, or controller-side movement overrides.

## Build

```sh
cmake -S . -B /tmp/simplat-build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build /tmp/simplat-build --parallel
ctest --test-dir /tmp/simplat-build --output-on-failure
```

CMake also builds the React/Vite Web Observatory when Node.js and npm are available.

## Run

```sh
/tmp/simplat-build/simplat --seed 42 --agents 300 --size 96x96 --brain --batch 5000
/tmp/simplat-build/simplat --seed 17 --agents 24 --size 64x64 --brain --forensics
/tmp/simplat-build/simplat --seed 42 --agents 300 --size 96x96 --brain --tui
/tmp/simplat-build/simplat --seed 42 --agents 300 --size 96x96 --brain --web 8765
/tmp/simplat-build/simplat --seed 42 --agents 300 --size 96x96 --brain --batch 1000
```

`--sweep` (alias `--autotune`) compares regeneration, metabolism and division-threshold combinations across deterministic trials, ranking only by final living population and the energy actually held by those agents; it does not reward particular action counts.

`--brain` enables the recurrent controller. `--neat` remains a deprecated command-line alias only; it does not load or run NEAT. Without either flag no controller supplies intents, so the no-controller baseline idles and eventually starves. CLI commands include `step`, `run`, `inspect`, `story`, `log`, `brain`, `map`, `status`, `save`, `load`, `tui`, and `quit`.

For debugging, `--forensics` runs 10,000 ticks; `--forensics-ticks N` changes the duration. `--trace-agent ID` selects a particular living agent trace and `--trace-limit N` controls its displayed length. Forensic output includes the energy ledger, population turnover, event-time lineage labels, births, construction, behavior leaders, and the current recurrent-controller summary. It counts neural compute and failed-action costs as energy sinks. World snapshots use `SIMPLAT2D 14` (readers retain compatibility with versions 1–13); controller snapshots use `RNN4`. The tick path remains allocation-free.

## Controller and selection model

The recurrent controller has 28 normalized sensory inputs, 8 recurrent hidden floats, and 8 outputs: four cardinal moves, harvest, attack, share, and idle. Inputs describe energy/health, resources on the current and four cardinal cells, local occupancy/passability, gestation and cooldowns, nearby-agent density, recent action result, exits, and a visible resource-patch direction/energy/distance signal. The controller does not observe `clan_id`. It has no availability masks, hunger reflex, BFS escape route, revisit override, or hidden action-specific rewards.

Its fixed topology has 352 possible connections. Enabled active connections are charged 0.002 energy per controller tick, accumulated with a per-agent fractional remainder. An agent divides only after reaching the configured energy threshold (default 2,400); half its current energy is escrowed during gestation and becomes the newborn's starting energy only on birth. Gaussian mutations are applied to an inherited parent's weights on successful reproduction. Energy acquisition, survival, offspring viability, and the cost of computation are the selection process.

Harvesting is restricted to the current tile or one cardinal neighbor. Fertile tiles regrow slowly (64 ticks by default). Invalid attempted actions cost 0.25 energy on average via a persisted per-agent fractional accumulator. A fixed SoA storage pool is preallocated before simulation to preserve allocation-free ticks; it is a memory ceiling, not an ecological carrying-capacity or reproduction gate. Same-lineage agents receive no combat immunity, free sharing permission, or upkeep discount. `clan_id` is retained as inherited lineage/display metadata only.

Passive generator output is disabled. Batteries and structures only store energy that agents actually deposit or pay to build. The current recurrent output set does not include construction, transfer, or obstacle-breaking actions; those engine primitives remain available to explicit intents and can be reintroduced to the controller after the movement/foraging/reproduction loop is better established. No map-area or spacing quotas limit structures.

## Web Observatory and TUI

The Web client is served by the same C++ process at `http://127.0.0.1:PORT/`. Its Canvas field fills the viewport edge-to-edge; the HUD floats above it and agent details open only after selection. The inspector shows recurrent hidden-unit count, active connections, current/previous action, lineage label, and controller hash rather than NEAT genome/species/fitness data.

The server binds to loopback and validates the `Host` header. State-changing POST requests must include a matching loopback `Origin`. `/api/command` rejects arbitrary `save PATH` and `load PATH`; fixed snapshot controls use `simplat-web.snapshot`. Both `run N` and `step N` are capped at 32 ticks per request. Request headers and bodies are bounded.

The terminal viewport opens with `--tui` (or `--gui`). Arrow keys/HJKL move the inspection cursor; WASD pans; `+`/`-` zoom; Space/P pauses or resumes; N advances one tick; `[`/`]` changes speed through 1x to 32x; `:` opens the command prompt. Q/Escape exits the viewport.

## Verification

CTest includes `simplat_smoke` (local energy economy, birth/occupancy and quota-free structure rules), `simplat_recurrent_test` (recurrent state, inheritance, deterministic replay, zero allocations, zero-output extinction and paired ablation), and `simplat_web_security_test` (loopback Host/Origin checks).

The paired ablation fixture uses 48 founders on a 96×96 world, 8-tick natural regeneration, 8-tick baseline metabolism, a 2,400-energy division threshold, and a 4,000-tick horizon. Across eight matched seeds, the inherited/mutated population must beat the independent-random control in at least five pairs and retain at least 1.5× the aggregate living population and live energy. It is an acceptance test for selection signal, not a claim that the default scarce world is equally productive.

## Repository layout

- `src/` — engine, CLI, renderer, Web HTTP server, and TUI.
- `include/sim/` — public engine, mod API, and Web security interface.
- `mods/recurrent_brain/` — recurrent controller implementation and documentation.
- `tests/` — smoke, recurrent/ablation, Web security, and benchmark programs.
- `docs/` — architecture and project status.
- `tools/` — optional development utilities.

The optional dialogue generator is documented in [tools/README.md](tools/README.md).
