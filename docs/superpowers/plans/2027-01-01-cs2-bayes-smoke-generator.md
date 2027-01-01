# CS2 Bayesian Smoke Generator Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build a self-contained Windows x64 C++20 CS2 client DLL for `-insecure` offline listen servers that finds smoke lineups from a fixed standing position to a marked target using Bayesian Optimization driven via in-game chat.

**Architecture:** Clean DAG separating pure C++20/Eigen Bayesian Optimization (`src/Optimizer/`) and chat command routing (`src/Commands/`) from CS2 engine hooks (`src/Game/`) and `-insecure` lifecycle/safety (`src/Core/`, `src/Smokes.cpp`), sharing plain PODs via `src/Common/Types.hpp`. Pure math, bandit scheduling, chat parsing, pattern scanning, and the trial state machine are unit-tested natively with Catch2 before touching live CS2.

**Tech Stack:** C++20, MSVC x64 (`/W4 /WX /permissive- /arch:AVX2`), CMake 3.25+, Eigen 3.4+ (FetchContent, optional `SMOKES_USE_MKL`), MinHook (FetchContent), Catch2 v3 (FetchContent).

**Spec:** [2027-01-01-cs2-bayes-smoke-generator-design.md](file:///d:/Projects/Smokes/docs/superpowers/specs/2027-01-01-cs2-bayes-smoke-generator-design.md)

## Global Constraints

- Platform: Windows x64, C++20, CMake build, single self-contained `.dll`.
- Safety Gate: `Smokes.cpp` / `SafetyGate` must verify `-insecure` in `GetCommandLineW()`; if absent, abort/unload immediately without installing any hooks.
- Naming (EDK2-style): `PascalCase` files, `PascalCase` functions, `PascalCase` types/structs, `kPascalCase` constants, `m_` private members.
- Formatting & Linting: `.clang-format` (LLVM base, 4-space indent, 100-col, `PointerAlignment: Left`), `.clang-tidy` (`bugprone-*`, `modernize-*`, `performance-*`, `readability-*`), MSVC `/W4 /WX /permissive- /arch:AVX2`.
- Hook Safety: `noexcept` on all CS2 hook callbacks (`CreateMove`, game events); RAII hook guards (`ScopedHook`); `std::span` / `std::optional` / `std::expected`.
- Testability Split: `src/Optimizer/` and `src/Common/` must include zero Win32 or CS2 headers.

## Review Focus

1. **Duplicate / ill-conditioned GP samples**: Calling `GaussianProcess::Fit` with identical or near-identical points must not produce `NaN` or fail Cholesky decomposition (`m_NoiseVar` jitter floor). Covered in Task 2.
2. **Yaw wrap-around across ±180°**: Origin-to-target `base_yaw` near `±179°` must wrap candidate yaws cleanly into `[-180°, +180°]` instead of clamping or jumping 360°. Covered in Task 3.
3. **Timeout / out-of-bounds detonation (`loss = 9999.0`)**: Repeated failed throws must not poison the GP or deadlock the bandit/state machine; `host_timescale` must always restore to `1.0`. Covered in Tasks 3 & 6.
4. **Malformed / out-of-order chat commands**: `!find` before `!target`, invalid numeric args (`!find -5 abc`), or `!stop` while idle must return clear chat feedback without crashing. Covered in Task 4.
5. **Missing `-insecure` flag or partial substring match**: Command lines like `-insecure_fake` or missing `-insecure` must fail `SafetyGate::HasInsecureFlag` and block all hook installation. Covered in Task 5.

---

### Task 1: Project Scaffolding, Hygiene Configs & Common Types

**Files:**
- Create: `CMakeLists.txt`
- Create: `CMakePresets.json`
- Create: `.clang-format`
- Create: `.clang-tidy`
- Create: `src/Common/Types.hpp`
- Test: `tests/TypesTests.cpp`

**Interfaces:**
- Produces (`src/Common/Types.hpp`, namespace `Smokes`):
  - `struct Vec3 { float X, Y, Z; };`
  - `struct Angle { float Pitch, Yaw; };`
  - `enum class ButtonMode { Lmb, Rmb, LmbRmb };`
  - `enum class MoveMode { Stand, Jump, WJump, Run, RunJump };`
  - `struct ThrowMode { ButtonMode Button; MoveMode Move; };`
  - `struct ThrowSpec { Vec3 Origin; Angle ViewAngle; ThrowMode Mode; int RunTicks; };`
  - `struct TrialResult { ThrowSpec Spec; std::optional<Vec3> DetonationPos; double Loss; bool TimedOut; };`
  - `double ComputeLoss(const Vec3& Landing, const Vec3& Target) noexcept;` (`hypot(dx, dy) + 1.5 * |dz|`)
  - `float NormalizeYaw(float Yaw) noexcept;` (wraps into `[-180.0f, 180.0f]`)

- [ ] **Step 1: Create CMake, presets, `.clang-format`, `.clang-tidy`, and `src/Common/Types.hpp`**
  Configure `SmokesCore` (static lib for pure C++20 modules), `Smokes` (SHARED DLL), `SmokesTests` (Catch2), and `SMOKES_USE_MKL` option. Enable `/W4 /WX /permissive- /arch:AVX2` on MSVC.
- [ ] **Step 2: Write `tests/TypesTests.cpp`**
  Test `ComputeLoss` (exact XY distance, `1.5 * |dz|` elevation penalty) and `NormalizeYaw` (`190 -> -170`, `-190 -> 170`, `180 -> 180`).
- [ ] **Step 3: Configure, build, and run tests**
  Run: `cmake --preset x64-debug; cmake --build --preset x64-debug; ctest --preset x64-debug --output-on-failure`
  Expected: `TypesTests` PASS.
- [ ] **Step 4: Commit**
  `git init; git add CMakeLists.txt CMakePresets.json .clang-format .clang-tidy src/Common/Types.hpp tests/TypesTests.cpp; git commit -m "chore: scaffold CMake, hygiene configs, and common types"`

---

### Task 2: Matérn-3/2 Gaussian Process & Expected Improvement

**Files:**
- Create: `src/Optimizer/GaussianProcess.hpp`
- Create: `src/Optimizer/GaussianProcess.cpp`
- Create: `src/Optimizer/Acquisition.hpp`
- Create: `src/Optimizer/Acquisition.cpp`
- Test: `tests/GaussianProcessTests.cpp`

**Interfaces:**
- Produces (`namespace Smokes::Optimizer`):
  - `struct Prediction { double Mean; double StdDev; };`
  - `class GaussianProcess`:
    - `explicit GaussianProcess(double LengthScale = 1.0, double NoiseVar = 1e-4) noexcept;`
    - `[[nodiscard]] bool Fit(std::span<const Eigen::VectorXd> Samples, std::span<const double> Losses) noexcept;`
    - `[[nodiscard]] std::optional<Prediction> Predict(const Eigen::VectorXd& Point) const noexcept;`
  - `[[nodiscard]] double ExpectedImprovement(const Prediction& Pred, double BestLoss, double Xi = 0.01) noexcept;`

- [ ] **Step 1: Write failing tests in `tests/GaussianProcessTests.cpp`**
  - `Fit` + `Predict` on 1D/2D quadratic recovers mean near training points with small `StdDev`, larger `StdDev` far from samples.
  - Duplicate samples (`x1 == x2`) still succeed (`Fit == true`) with finite `Mean`/`StdDev` (Review Focus #1).
  - `ExpectedImprovement` returns `0.0` when `StdDev <= 1e-12`, and prefers lower mean / higher uncertainty.
- [ ] **Step 2: Run test to verify failure**
  Run: `cmake --build --preset x64-debug --target SmokesTests`
  Expected: FAIL (missing headers/symbols).
- [ ] **Step 3: Implement `GaussianProcess` (Matérn-3/2 kernel + Eigen `LLT` Cholesky) and `ExpectedImprovement`**
  Matérn-3/2: $k(r) = (1 + \sqrt{3} r / \ell) \exp(-\sqrt{3} r / \ell)$. Add `m_NoiseVar` diagonal jitter for numerical stability.
- [ ] **Step 4: Run tests**
  Run: `cmake --build --preset x64-debug --target SmokesTests; ctest --preset x64-debug --output-on-failure`
  Expected: PASS.
- [ ] **Step 5: Commit**
  `git add src/Optimizer/ tests/GaussianProcessTests.cpp; git commit -m "feat(optimizer): add Matern-3/2 GP and Expected Improvement"`

---

### Task 3: Lazy UCB Multi-Mode Smoke Optimizer & Perturbation Check

**Files:**
- Create: `src/Optimizer/SmokeOptimizer.hpp`
- Create: `src/Optimizer/SmokeOptimizer.cpp`
- Test: `tests/SmokeOptimizerTests.cpp`

**Interfaces:**
- Consumes: `Smokes::Types`, `GaussianProcess`, `ExpectedImprovement`
- Produces (`namespace Smokes::Optimizer`):
  - `struct OptimizerConfig { double Tolerance = 25.0; int Budget = 150; int WarmStartPerMode = 4; float YawMarginDeg = 45.0f; };`
  - `struct StabilityReport { int Passed; int Total; bool IsStable; };`
  - `enum class SearchPhase { Searching, StabilityCheck, Done };`
  - `class SmokeOptimizer`:
    - `SmokeOptimizer(Vec3 Origin, Vec3 Target, OptimizerConfig Config = {}) noexcept;`
    - `[[nodiscard]] std::optional<ThrowSpec> SuggestNext() noexcept;`
    - `void Observe(const TrialResult& Result) noexcept;`
    - `[[nodiscard]] SearchPhase GetPhase() const noexcept;`
    - `[[nodiscard]] std::optional<TrialResult> GetBestResult() const noexcept;`
    - `[[nodiscard]] std::optional<StabilityReport> GetStabilityReport() const noexcept;`
    - `[[nodiscard]] int GetTrialCount() const noexcept;`

- [ ] **Step 1: Write failing tests in `tests/SmokeOptimizerTests.cpp`**
  - Synthetic smooth + cliff smoke simulator: converges within `Tolerance` (25.0) well under 150 trials, then automatically transitions to `StabilityCheck` (4 perturbation throws at `±0.2°` pitch/yaw) and `Done` with `StabilityReport`.
  - Lazy mode opening: first 4 trials use highest-prior mode (`Lmb` + `Stand`), does not exhaust 150-trial budget on upfront 15-mode warm-start.
  - Yaw wrap-around when target is at `base_yaw = 179°` produces normalized yaws in `[-180°, 180°]` (Review Focus #2).
  - Timeout trials (`Loss = 9999.0`, `TimedOut = true`) do not produce `NaN` or stall suggestions (Review Focus #3).
- [ ] **Step 2: Run test to verify failure**
  Run: `cmake --build --preset x64-debug --target SmokesTests`
  Expected: FAIL.
- [ ] **Step 3: Implement `SmokeOptimizer`**
  Prioritized 15-mode list (`Lmb+Stand`, `Lmb+Jump`, `Lmb+WJump`, then remaining 12). UCB-bandit selects between opened modes and opening the next unopened mode; each opened mode runs 4 Sobol/quasi-random points before Matérn-3/2 EI over candidate pool. On `Loss <= Tolerance` or budget exhaustion, queues 4 `±0.2°` perturbation throws around best hit.
- [ ] **Step 4: Run tests**
  Run: `cmake --build --preset x64-debug --target SmokesTests; ctest --preset x64-debug --output-on-failure`
  Expected: PASS.
- [ ] **Step 5: Commit**
  `git add src/Optimizer/SmokeOptimizer.* tests/SmokeOptimizerTests.cpp; git commit -m "feat(optimizer): add lazy UCB multi-mode SmokeOptimizer with stability check"`

---

### Task 4: Chat Command Parser & Router

**Files:**
- Create: `src/Commands/ChatRouter.hpp`
- Create: `src/Commands/ChatRouter.cpp`
- Test: `tests/ChatRouterTests.cpp`

**Interfaces:**
- Consumes: `Smokes::Types`
- Produces (`namespace Smokes::Commands`):
  - `enum class CommandKind { None, SetTargetCrosshair, SetTargetHere, Find, Stop, Demo, Status };`
  - `struct ParsedCommand { CommandKind Kind = CommandKind::None; double Tolerance = 25.0; int Budget = 150; std::string Error; };`
  - `[[nodiscard]] ParsedCommand ParseChatCommand(std::string_view Message) noexcept;`
  - `[[nodiscard]] std::string FormatLineupSummary(const TrialResult& Best, std::optional<Optimizer::StabilityReport> Stability);`

- [ ] **Step 1: Write failing tests in `tests/ChatRouterTests.cpp`**
  - Parses `!target`, `!target here`, `!find`, `!find 20 100`, `!stop`, `!demo`, `!status`.
  - Non-command text returns `CommandKind::None`.
  - Invalid args (`!find -5 abc`, `!find 0`) return `CommandKind::None` with non-empty `Error` (Review Focus #4).
  - `FormatLineupSummary` includes `setpos`, `setang`, throw mode, distance, and stability warning when `< 4/4`.
- [ ] **Step 2: Run test to verify failure**
  Run: `cmake --build --preset x64-debug --target SmokesTests`
  Expected: FAIL.
- [ ] **Step 3: Implement `ParseChatCommand` and `FormatLineupSummary`**
- [ ] **Step 4: Run tests**
  Run: `cmake --build --preset x64-debug --target SmokesTests; ctest --preset x64-debug --output-on-failure`
  Expected: PASS.
- [ ] **Step 5: Commit**
  `git add src/Commands/ tests/ChatRouterTests.cpp; git commit -m "feat(commands): add chat command parser and lineup formatter"`

---

### Task 5: Safety Gate, ScopedHook & AOB Pattern Scanner

**Files:**
- Create: `src/Core/SafetyGate.hpp`
- Create: `src/Core/SafetyGate.cpp`
- Create: `src/Core/ScopedHook.hpp`
- Create: `src/Game/Offsets.hpp`
- Create: `src/Game/Offsets.cpp`
- Test: `tests/CoreAndScannerTests.cpp`

**Interfaces:**
- Produces:
  - `Smokes::Core::HasInsecureFlag(std::wstring_view CommandLine) noexcept -> bool`
  - `Smokes::Core::IsSafeEnvironment() noexcept -> bool` (checks `GetCommandLineW()`)
  - `Smokes::Core::ScopedHook` (RAII wrapper around MinHook `MH_CreateHook`/`MH_EnableHook`/`MH_RemoveHook`)
  - `Smokes::Game::ScanPattern(std::span<const std::byte> Buffer, std::string_view Pattern) noexcept -> std::optional<std::size_t>` (IDA-style `"48 89 5C 24 ? 57"`)

- [ ] **Step 1: Write failing tests in `tests/CoreAndScannerTests.cpp`**
  - `HasInsecureFlag`: `L"cs2.exe -insecure"` -> `true`, `L"cs2.exe -novid -insecure -console"` -> `true`, `L"cs2.exe"` -> `false`, `L"cs2.exe -insecure_fake"` -> `false` (Review Focus #5).
  - `ScanPattern`: finds exact and wildcard (`?`) byte patterns in a synthetic buffer, returns `std::nullopt` when absent.
- [ ] **Step 2: Run test to verify failure**
  Run: `cmake --build --preset x64-debug --target SmokesTests`
  Expected: FAIL.
- [ ] **Step 3: Implement `SafetyGate`, `ScopedHook`, and `Offsets::ScanPattern`**
- [ ] **Step 4: Run tests**
  Run: `cmake --build --preset x64-debug --target SmokesTests; ctest --preset x64-debug --output-on-failure`
  Expected: PASS.
- [ ] **Step 5: Commit**
  `git add src/Core/ src/Game/Offsets.* tests/CoreAndScannerTests.cpp; git commit -m "feat(core): add -insecure SafetyGate, ScopedHook, and AOB scanner"`

---

### Task 6: CS2 Engine Interfaces, CreateMove State Machine & Smoke Event Listener

**Files:**
- Create: `src/Game/Interfaces.hpp`
- Create: `src/Game/Interfaces.cpp`
- Create: `src/Game/TrialController.hpp`
- Create: `src/Game/TrialController.cpp`
- Create: `src/Game/CreateMoveHook.hpp`
- Create: `src/Game/CreateMoveHook.cpp`
- Create: `src/Game/SmokeEventListener.hpp`
- Create: `src/Game/SmokeEventListener.cpp`
- Test: `tests/TrialControllerTests.cpp`

**Interfaces:**
- Consumes: `Smokes::Types`, `Smokes::Optimizer::SmokeOptimizer`, `Smokes::Core::ScopedHook`
- Produces:
  - `struct IGameBridge` (pure virtual interface for `ExecuteCommand`, `SetTimescale`, `ZeroVelocity`, `PrintChat`, `GetPlayerPos`, `RaycastTarget`) — enables unit-testing `TrialController` without CS2.
  - `class TrialController`:
    - `void StartSearch(Vec3 Origin, Vec3 Target, Optimizer::OptimizerConfig Config) noexcept;`
    - `void StartDemo(const ThrowSpec& Spec) noexcept;`
    - `void Stop() noexcept;`
    - `void OnTick(InputButtons& OutButtons, Angle& OutAngle, float DeltaTime) noexcept;`
    - `void OnSmokeDetonated(Vec3 Pos) noexcept;`

- [ ] **Step 1: Write failing tests in `tests/TrialControllerTests.cpp`**
  - Mock `IGameBridge`: verify state transitions `IDLE -> RESET -> AIM -> RUN_HOLD -> THROW -> FAST_FORWARD -> WAIT_DETONATE -> REPORT`.
  - Verify `SetTimescale(10.0f)` after throw and `SetTimescale(1.0f)` on detonation, timeout, and `Stop()` (Review Focus #3).
  - Verify practice cvars applied on `StartSearch` and `ent_remove_all smokegrenade_projectile` on `RESET`.
- [ ] **Step 2: Run test to verify failure**
  Run: `cmake --build --preset x64-debug --target SmokesTests`
  Expected: FAIL.
- [ ] **Step 3: Implement `TrialController`, `Interfaces`, `CreateMoveHook` (`noexcept`), and `SmokeEventListener` (`noexcept`)**
- [ ] **Step 4: Run tests**
  Run: `cmake --build --preset x64-debug --target SmokesTests; ctest --preset x64-debug --output-on-failure`
  Expected: PASS.
- [ ] **Step 5: Commit**
  `git add src/Game/ tests/TrialControllerTests.cpp; git commit -m "feat(game): add TrialController state machine and CS2 hooks"`

---

### Task 7: DLL Entry Point (`src/Smokes.cpp`) & `-insecure` Injector Tool

**Files:**
- Create: `src/Smokes.hpp`
- Create: `src/Smokes.cpp`
- Create: `tools/Injector/Main.cpp`
- Modify: `CMakeLists.txt` (add `SmokesInjector` executable target)

**Interfaces:**
- Consumes: `SafetyGate`, `Interfaces`, `CreateMoveHook`, `SmokeEventListener`, `ChatRouter`, `TrialController`
- Produces: `Smokes.dll` and `SmokesInjector.exe`

- [ ] **Step 1: Implement `src/Smokes.hpp` / `src/Smokes.cpp`**
  `DllMain` spawns init thread; init thread calls `SafetyGate::IsSafeEnvironment()` first (aborts/unloads if false), initializes MinHook + CS2 interfaces + hooks, polls `VK_END` for clean unhook/unload.
- [ ] **Step 2: Implement `tools/Injector/Main.cpp`**
  Finds `cs2.exe`, verifies `-insecure` in target process command line before calling `LoadLibraryA` on `Smokes.dll`.
- [ ] **Step 3: Full build & test verification**
  Run: `cmake --build --preset x64-debug; ctest --preset x64-debug --output-on-failure`
  Expected: `Smokes.dll`, `SmokesInjector.exe`, and all Catch2 tests build and PASS with zero warnings (`/W4 /WX`).
- [ ] **Step 4: Commit**
  `git add src/Smokes.* tools/Injector/ CMakeLists.txt; git commit -m "feat: add Smokes.dll entry point and -insecure injector"`
