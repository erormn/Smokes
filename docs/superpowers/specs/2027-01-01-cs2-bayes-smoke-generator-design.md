# CS2 Bayesian Smoke Generator — Design Spec

## Intent & Why
Build an offline-only CS2 smoke lineup finder that runs inside a local `-insecure` listen server. A player stands at a chosen position, marks a target destination, and triggers a search via in-game chat. The tool uses Bayesian Optimization (BO) to find valid throw parameters (view angles, throw strength, movement, and run duration) whose smoke blooms at the target, then reports and demonstrates the lineup.

## Goals, Non-Goals, Anti-Goals
- **Goals**
  - Work on any offline CS2 map in a local listen server launched with `-insecure`.
  - Support all throw types: static (`stand`, `jump`) and movement (`W-jump`, `run`, `run+jump`) across all button modes (`LMB`, `RMB`, `LMB+RMB`) plus continuous `run_ms` duration.
  - Drive entirely via in-game chat commands (`!target`, `!find`, `!stop`, `!demo`, `!status`).
  - Converge quickly using warm-started Bayesian Optimization and `host_timescale` acceleration.
  - Output reproducible `setpos` / `setang` + throw type instructions and allow in-game playback (`!demo`).
- **Non-Goals**
  - Discovering new standing positions across the map (origin is fixed to where the player starts `!find`).
  - Multiplayer, VAC-secured servers, or external server plugins (Metamod/CounterStrikeSharp).
  - Offline physics re-implementation outside the CS2 engine.
- **Anti-Goals**
  - Loading or hooking anything when `-insecure` is absent (hard safety gate).
  - Pixel-fragile lineups that fail on ±0.1° jitter without warning or robustness check.

## Constraints
- **Platform**: Windows x64, C++20, CMake build, single self-contained `.dll`.
- **Safety Gate**: On `DllMain` / init thread, inspect `GetCommandLineW()` for `-insecure`. If missing, log and immediately abort/unload without installing any hooks.
- **Offsets/Signatures**: Pattern-scanned (AOB) at startup against `client.dll` / `engine2.dll` / `tier0.dll` (and `server.dll` in the same listen-server process where needed for velocity zeroing) rather than hardcoded RVAs, isolated in one module (`offsets.hpp`) for easy maintenance across CS2 updates.

## Approaches Considered
1. **Pure C++ Metamod:Source plugin**: Server-side API, stable across updates, single DLL. Rejected by user in favor of zero-Metamod listen-server workflow.
2. **C++ Metamod:Source plugin + Python BO sidecar**: Fast BO iteration in Python (`optuna`/`botorch`), two processes. Rejected for same reason + user wants pure C++.
3. **C++ Client DLL (`-insecure` listen server)** *(Selected)*: Injected into local `-insecure` CS2 client. No Metamod install, tick-perfect client `CreateMove` inputs for movement throws (`W-jump`, `run-throw`), embedded C++ BO. Trade-off: requires pattern maintenance when CS2 updates.

## Architecture & Components

### 1. Safety & Lifecycle (`src/Smokes.hpp`, `src/Smokes.cpp`, `src/Core/`)
- `src/Smokes.cpp` hosts `DllMain` and spawns the init thread.
- `src/Common/Types.hpp` holds shared PODs (`Vec3`, `Angle`, `ThrowSpec`, `TrialResult`) so `Optimizer`, `Game`, and `Commands` stay decoupled.
- Verifies `-insecure` in process command line; verifies local listen server (`sv_cheats 1` enabled via console interface before running searches).
- Clean detach/unhook on unload or panic key (`END`).

### 2. CS2 Engine Hooks & Interfaces (`game/`)
- **Pattern Scanner & Interfaces**: Resolves `ICVar`, `IEngineClient`, `IGameEventManager2`, `CSource2Client`, and `CCSGOInput` (`CreateMove`).
- **Chat Hook**: Intercepts local player chat (`!target`, `!find [tolerance] [budget]`, `!stop`, `!demo`, `!status`) and prints formatted responses to local chat/console.
- **Event Listener**: Subscribes to `smokegrenade_detonate` (`x`, `y`, `z`, `userid`) to capture exact smoke bloom coordinates.
- **Input / Tick Controller (`CreateMove` hook)**:
  - State machine per trial: `IDLE -> RESET -> AIM -> RUN_HOLD -> THROW -> FAST_FORWARD -> WAIT_DETONATE -> REPORT`.
  - `RESET`: Auto-applies practice cvars on `!find` start (`sv_cheats 1`, `sv_infinite_ammo 1`, `mp_ignore_round_win_conditions 1`), cleans up lingering smoke entities (`ent_remove_all smokegrenade_projectile`), teleports via `setpos <origin>; setang <pitch> <yaw>; noclip 0`, zeroes velocity (via `server.dll` local-player velocity write or brief settle fallback), and equips `weapon_smokegrenade`.
  - `THROW`: Injects exact tick-level buttons (`IN_ATTACK`, `IN_ATTACK2`, `IN_JUMP`, `IN_FORWARD`) for the selected throw mode and `run_ms` tick count.
  - `FAST_FORWARD`: Sets `host_timescale` (e.g. `8.0`–`16.0`, configurable) after grenade release, restores `1.0` on detonation or timeout (e.g. 6s game-time).

### 3. Bayesian Optimizer (`optimizer/`)
- **Search Space**:
  - Continuous: `pitch` ∈ `[-89°, +10°]`, `yaw` ∈ `[base_yaw - 45°, base_yaw + 45°]` (auto-centered via `atan2(dy, dx)` from origin to target; widens if no hit), `run_ticks` ∈ `[0, 64]` (only active for `run` / `run+jump`).
  - Discrete throw modes: `{LMB, RMB, LMB+RMB} × {stand, jump, w_jump, run, run_jump}`.
- **Strategy**:
  - **Lazy-opened multi-mode BO**: Independent BO state per discrete mode, managed by a UCB-bandit scheduler. Modes open lazily on demand (prioritizing `LMB+stand`, `LMB+jump`, `LMB+w_jump` first) with 4 Sobol warm-start points per opened mode, so a 150-throw default budget spends most evals in active Matérn-3/2 EI optimization rather than exhausting the budget on upfront sampling.
  - Surrogate: **Matérn-3/2 Gaussian Process** (implemented in C++ with Eigen or minimal Cholesky solver) + Expected Improvement (EI) acquisition, chosen over RBF to handle sharp wall-bounce cliffs.
- **Objective Function**:
  - `loss = hypot(dx, dy) + 1.5 * |dz|` (penalizes roof/wrong-elevation landings).
  - Timeout / no detonation (e.g. out-of-bounds) returns high penalty (`9999.0`).
- **Stopping & Robustness**:
  - Early stop when `loss <= tolerance` (default `25.0` units; CS2 smoke radius ~144u) or total `budget` (default `150` throws) exhausted.
  - Mandatory 4-point post-search perturbation check (`±0.2°` pitch/yaw) around the best hit; reports stability score (e.g. `4/4 stable` or `2/4 fragile — warning`) without rejecting the hit.

### 4. Chat UX (`commands/`)
- `!target` — Saves player's current eye/crosshair raycast hit (or current feet position with `!target here`) as target `(x, y, z)`.
- `!find [tol] [budget]` — Locks current feet position as `origin`, starts BO loop, prints periodic progress to chat, stops on hit or budget, prints `setpos` / `setang` + throw type + distance.
- `!stop` — Aborts active search, restores `host_timescale 1`.
- `!demo` — Teleports to `origin` and replays the best found throw at `host_timescale 1`.
- `!status` — Prints current origin, target, trial count, and best distance so far.

## Decisions Made (Builder Defaults)
- **Math backend**: Header-only Eigen 3.4+ (via CMake FetchContent) compiled with `/arch:AVX2` SIMD acceleration (and optional `SMOKES_USE_MKL` / OpenBLAS toggle via `EIGEN_USE_BLAS` for larger workloads; for ~150×150 GP Cholesky, AVX2 SIMD runs in sub-millisecond with zero extra runtime DLLs).
- **Hooking library**: MinHook (via CMake FetchContent) for `CreateMove` / chat hooks.
- **Target picking**: `!target` defaults to crosshair raycast impact point; `!target here` uses player feet position.
- **Timescale**: Default `host_timescale 10` during flight, `1` during input/reset/demo.

## Code Hygiene & Styling
- **Naming (EDK2-style)**: `PascalCase` files (`GaussianProcess.hpp`, `CreateMoveHook.cpp`), `PascalCase` functions (`SuggestNextPoint()`), `PascalCase` types/structs, `kPascalCase` constants, `m_` private members.
- **Formatting & Linting**: `.clang-format` (LLVM base, 4-space indent, 100-col, `PointerAlignment: Left`), `.clang-tidy` (`bugprone-*`, `modernize-*`, `performance-*`, `readability-*`), MSVC `/W4 /WX /permissive- /arch:AVX2`.
- **Hook Safety**: `noexcept` on all CS2 hook callbacks, RAII hook guards, `std::span` / `std::optional` / `std::expected`.
- **Testability Split**: `src/Optimizer/` is pure C++20 + Eigen (zero Win32/CS2 headers), unit-tested with Catch2.

## Open / Left to Builder
- Exact AOB patterns for current CS2 build (`CreateMove`, `CCSGOInput`, chat print/intercept, `IGameEventManager2`).
- Injector helper (minimal `LoadLibraryA` CLI launcher in `tools/injector/` for convenience on `-insecure` CS2).
