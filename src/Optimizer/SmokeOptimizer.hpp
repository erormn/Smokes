#pragma once

#include "Common/Types.hpp"
#include "Optimizer/GaussianProcess.hpp"

#include <array>
#include <optional>
#include <random>
#include <vector>

namespace Smokes::Optimizer {

struct OptimizerConfig {
    double Tolerance = 25.0;
    int Budget = 150;
    int WarmStartPerMode = 4;
    float YawMarginDeg = 45.0f;
    float SpotRadius = 96.0f;
    bool StaticOnly = true;
};

struct StabilityReport {
    int Passed = 0;
    int Total = 0;
    bool IsStable = false;
};

enum class SearchPhase { Searching, StabilityCheck, Done };

class SmokeOptimizer {
public:
    SmokeOptimizer(Vec3 Origin, Vec3 Target, OptimizerConfig Config = {}) noexcept;

    [[nodiscard]] std::optional<ThrowSpec> SuggestNext() noexcept;
    void Observe(const TrialResult& Result) noexcept;

    [[nodiscard]] SearchPhase GetPhase() const noexcept { return m_Phase; }
    [[nodiscard]] std::optional<TrialResult> GetBestResult() const noexcept { return m_BestResult; }
    [[nodiscard]] std::optional<StabilityReport> GetStabilityReport() const noexcept {
        return m_StabilityReport;
    }
    [[nodiscard]] int GetTrialCount() const noexcept { return m_TrialCount; }

private:
    struct ModeState {
        ThrowMode Mode{};
        bool Opened = false;
        std::vector<Eigen::VectorXd> Samples;
        std::vector<double> Losses;
        double BestLoss = kTimeoutLoss;
        GaussianProcess Gp{0.12, 1e-3};
    };

    [[nodiscard]] std::size_t SelectModeIndex() noexcept;
    [[nodiscard]] ThrowSpec SuggestForMode(ModeState& State) noexcept;
    [[nodiscard]] Eigen::VectorXd EncodeSpec(const ThrowSpec& Spec) const noexcept;
    [[nodiscard]] ThrowSpec DecodePoint(const Eigen::VectorXd& NormPoint,
                                        ThrowMode Mode) const noexcept;
    void QueueStabilityChecks() noexcept;

    Vec3 m_Origin{};
    Vec3 m_Target{};
    OptimizerConfig m_Config{};
    float m_BaseYaw = 0.0f;
    SearchPhase m_Phase = SearchPhase::Searching;
    int m_TrialCount = 0;
    std::size_t m_LastModeIdx = 0;
    std::size_t m_ActiveModeCount = 0;

    std::array<ModeState, 15> m_Modes{};
    std::optional<TrialResult> m_BestResult{};
    std::vector<ThrowSpec> m_StabilityQueue{};
    int m_StabilityPassed = 0;
    int m_StabilityObserved = 0;
    std::optional<StabilityReport> m_StabilityReport{};
    std::mt19937 m_Rng{0x5A0CE5u};
};

} // namespace Smokes::Optimizer
