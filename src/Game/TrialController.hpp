#pragma once

#include "Common/Types.hpp"
#include "Optimizer/GrenadeSim.hpp"
#include "Optimizer/ParallelSearch.hpp"
#include "Optimizer/SmokeOptimizer.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>
#include <vector>

namespace Smokes::Game {

struct InputButtons {
    bool Attack = false;
    bool Attack2 = false;
    bool Jump = false;
    bool Forward = false;
};

class IGameBridge {
public:
    virtual ~IGameBridge() = default;
    virtual void ExecuteCommand(std::string_view Cmd) noexcept = 0;
    virtual void SetTimescale(float Scale) noexcept = 0;
    virtual void SetMouseButtons(bool LmbDown, bool RmbDown) noexcept = 0;
    virtual void ZeroVelocity() noexcept = 0;
    virtual void PrintChat(std::string_view Msg) noexcept = 0;
    virtual void PrintConsoleOnly(std::string_view Msg) noexcept { PrintChat(Msg); }
    virtual void PrintHudChatOnly(std::string_view Msg) noexcept { PrintChat(Msg); }
    [[nodiscard]] virtual Vec3 GetPlayerPos() const noexcept = 0;
    [[nodiscard]] virtual std::optional<Vec3> RaycastTarget() const noexcept = 0;
    [[nodiscard]] virtual std::optional<Optimizer::TraceHit>
    RaycastFromView(Angle /*ViewAngles*/) const noexcept {
        return std::nullopt;
    }
    virtual void DrawCircle(Vec3 /*Center*/, float /*Radius*/, int /*R*/, int /*G*/, int /*B*/,
                            float /*Alpha*/, float /*Duration*/,
                            bool /*NoDepthTest*/ = false) noexcept {}
    virtual void DrawLine(Vec3 /*Start*/, Vec3 /*End*/, int /*R*/, int /*G*/, int /*B*/,
                          float /*Duration*/, bool /*NoDepthTest*/ = false) noexcept {}
    [[nodiscard]] virtual const Optimizer::IWorldTracer* GetWorldTracer() const noexcept {
        return nullptr;
    }
    [[nodiscard]] virtual std::shared_ptr<const Optimizer::IWorldTracer>
    GetOfflineTracer() const noexcept {
        return nullptr;
    }
    [[nodiscard]] virtual std::string GetCurrentMapName() const noexcept { return {}; }
    virtual bool LoadOfflineMap(std::string_view /*MapName*/) noexcept { return false; }
};

enum class TrialState {
    Idle,
    PickingTarget,
    BgSearching,
    Simulating,
    Reset,
    Aim,
    RunHold,
    Throw,
    FastForward,
    WaitDetonate
};

enum class PickKind { Target, Origin };

class TrialController {
public:
    explicit TrialController(IGameBridge& Bridge) noexcept : m_Bridge(Bridge) {}
    ~TrialController() noexcept { JoinBgThread(); }

    void StartSearch(Vec3 Origin, Vec3 Target, Optimizer::OptimizerConfig Config = {}) noexcept;
    void StartSimSearch(Vec3 Origin, Vec3 Target, Optimizer::OptimizerConfig Config = {}) noexcept;
    void ToggleTargetPick(PickKind Kind, std::function<void(Vec3, float)> OnPicked) noexcept;
    void OnPickScroll(int WheelNotches) noexcept;
    void StartDemo(const ThrowSpec& Spec) noexcept;
    void StartFuzz(Vec3 Origin, int Count, bool JumpOnly = false) noexcept;
    void Stop() noexcept;

    void OnTick(InputButtons& OutButtons, Angle& OutAngle, float DeltaTime) noexcept;
    void OnSmokeDetonated(Vec3 Pos) noexcept;

    [[nodiscard]] bool IsActive() const noexcept {
        std::scoped_lock Lock(m_Mutex);
        return m_State != TrialState::Idle;
    }
    [[nodiscard]] bool IsPickingTarget() const noexcept {
        return m_IsPicking.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool ShouldSwallowAttack() const noexcept {
        if (m_IsPicking.load(std::memory_order_acquire)) {
            return true;
        }
        const auto NowNs = std::chrono::steady_clock::now().time_since_epoch().count();
        return NowNs < m_PickSwallowUntilNs.load(std::memory_order_acquire);
    }
    [[nodiscard]] bool WantsViewOverride() const noexcept {
        std::scoped_lock Lock(m_Mutex);
        return m_State != TrialState::Idle && m_State != TrialState::Simulating &&
               m_State != TrialState::BgSearching && m_State != TrialState::PickingTarget;
    }
    [[nodiscard]] std::optional<TrialResult> GetBestResult() const noexcept;
    [[nodiscard]] bool NextLineup(std::size_t& OutIndex, std::size_t& OutTotal,
                                  TrialResult& OutResult) noexcept;
    [[nodiscard]] int GetTrialCount() const noexcept;

private:
    void BeginNextTrial() noexcept;
    void FinishTrial(std::optional<Vec3> DetonationPos, bool TimedOut) noexcept;
    void StepSimSearch() noexcept;
    void FinishSimSearch() noexcept;
    void JoinBgThread() noexcept;

    enum class SimStage { Search, VerifyCandidates, Refine, Stability };

    mutable std::mutex m_Mutex;
    IGameBridge& m_Bridge;
    TrialState m_State = TrialState::Idle;
    bool m_IsDemo = false;
    Vec3 m_Target{};
    Optimizer::OptimizerConfig m_SimConfig{};
    SimStage m_SimStage = SimStage::Search;
    double m_SimBestSeen = kTimeoutLoss;
    int m_SimTrialsSinceImprove = 0;
    TrialResult m_SimRefined{};
    float m_RefineStep = 2.0f;
    int m_RefineEvals = 0;
    int m_RefineDirIdx = 0;
    bool m_RefineImproved = false;
    int m_StabIdx = 0;
    int m_StabPassed = 0;
    Angle m_StabNudgeDir{};
    bool m_StabNudged = false;
    std::chrono::steady_clock::time_point m_SimStartTime{};
    std::optional<TrialResult> m_LastSimBest;
    std::vector<TrialResult> m_VerifiedLineups;
    std::vector<TrialResult> m_SavedLineups;
    std::size_t m_CurrentLineupIdx = 0;
    bool m_DemoTrackSmoke = false;
    struct FuzzCase {
        ThrowSpec Spec{};
        Vec3 SimLand{};
        float SimFlightSec = 0.0f;
    };
    bool m_IsFuzzing = false;
    std::vector<FuzzCase> m_FuzzQueue;
    std::size_t m_FuzzIdx = 0;
    std::vector<double> m_FuzzErrors;
    double m_FuzzMaxErr = 0.0;
    std::string m_FuzzWorstLine;
    PickKind m_PickKind = PickKind::Target;
    std::atomic<int> m_ActivePickKind{0}; // 0=Target, 1=Origin
    std::atomic<float> m_PickTargetRadius{25.0f};
    std::atomic<float> m_PickOriginRadius{96.0f};
    std::function<void(Vec3, float)> m_OnTargetPicked;
    std::atomic<bool> m_IsPicking{false};
    std::atomic<std::int64_t> m_PickSwallowUntilNs{0};
    bool m_PickLmbWasDown = false;
    bool m_PickRmbWasDown = false;
    std::thread m_BgThread;
    std::atomic<bool> m_BgCancel{false};
    std::atomic<bool> m_BgDone{false};
    Optimizer::ParallelSearchResult m_BgResult{};
    std::vector<TrialResult> m_BgCandidates;
    std::size_t m_VerifyIdx = 0;
    int m_BgTotalTrials = 0;
    int m_BgSpotsSearched = 0;
    std::unique_ptr<Optimizer::SmokeOptimizer> m_Optimizer;
    std::optional<ThrowSpec> m_CurrentSpec;
    int m_StateTicks = 0;
    float m_FlightElapsed = 0.0f;
    float m_JumpStartZ = 0.0f;
    int m_JumpReleaseTick = -1;
};

} // namespace Smokes::Game
