#pragma once

#include "Common/Types.hpp"
#include "Optimizer/GrenadeSim.hpp"
#include "Optimizer/SmokeOptimizer.hpp"

#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>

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
    [[nodiscard]] virtual const Optimizer::IWorldTracer* GetWorldTracer() const noexcept {
        return nullptr;
    }
};

enum class TrialState { Idle, Simulating, Reset, Aim, RunHold, Throw, FastForward, WaitDetonate };

class TrialController {
public:
    explicit TrialController(IGameBridge& Bridge) noexcept : m_Bridge(Bridge) {}

    void StartSearch(Vec3 Origin, Vec3 Target, Optimizer::OptimizerConfig Config = {}) noexcept;
    void StartSimSearch(Vec3 Origin, Vec3 Target, Optimizer::OptimizerConfig Config = {}) noexcept;
    void StartDemo(const ThrowSpec& Spec) noexcept;
    void Stop() noexcept;

    void OnTick(InputButtons& OutButtons, Angle& OutAngle, float DeltaTime) noexcept;
    void OnSmokeDetonated(Vec3 Pos) noexcept;

    [[nodiscard]] bool IsActive() const noexcept {
        std::scoped_lock Lock(m_Mutex);
        return m_State != TrialState::Idle;
    }
    [[nodiscard]] std::optional<TrialResult> GetBestResult() const noexcept;
    [[nodiscard]] int GetTrialCount() const noexcept;

private:
    void BeginNextTrial() noexcept;
    void FinishTrial(std::optional<Vec3> DetonationPos, bool TimedOut) noexcept;
    void StepSimSearch() noexcept;
    void FinishSimSearch() noexcept;

    enum class SimStage { Search, Refine, Stability };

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
    std::chrono::steady_clock::time_point m_SimStartTime{};
    std::optional<TrialResult> m_LastSimBest;
    std::unique_ptr<Optimizer::SmokeOptimizer> m_Optimizer;
    std::optional<ThrowSpec> m_CurrentSpec;
    int m_StateTicks = 0;
    float m_FlightElapsed = 0.0f;
};

} // namespace Smokes::Game
