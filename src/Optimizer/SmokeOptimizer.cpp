#include "Optimizer/SmokeOptimizer.hpp"

#include "Optimizer/Acquisition.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Smokes::Optimizer {

namespace {
constexpr float kPitchMin = -89.0f;
constexpr float kPitchMax = 10.0f;
constexpr int kMaxRunTicks = 64;
constexpr float kRadToDeg = 57.295779513082320876f;
constexpr float kPerturbDeg = 0.2f;
constexpr int kCandidatePoolSize = 128;

[[nodiscard]] bool ModeUsesRunTicks(MoveMode Move) noexcept {
    return Move == MoveMode::Run || Move == MoveMode::RunJump;
}

[[nodiscard]] std::vector<ThrowMode> BuildModesForDistance(Vec3 Origin, Vec3 Target,
                                                           bool StaticOnly) {
    const float Dx = Target.X - Origin.X;
    const float Dy = Target.Y - Origin.Y;
    const float HorizDist = std::hypot(Dx, Dy);
    // Account for elevation drop (high-to-low throws travel farther than flat throws).
    const float DropBonus = std::max(0.0f, Origin.Z - Target.Z) * 1.5f;
    const float EffDist = std::max(0.0f, HorizDist - DropBonus);

    std::vector<ThrowMode> Modes;
    Modes.reserve(15);

    if (EffDist > 1300.0f) {
        Modes.push_back({ButtonMode::Lmb, MoveMode::Jump});
        if (EffDist > 1750.0f) {
            Modes.push_back({ButtonMode::Lmb, MoveMode::WJump});
        }
        if (EffDist <= 2150.0f) {
            Modes.push_back({ButtonMode::Lmb, MoveMode::Stand});
        }
    } else {
        Modes.push_back({ButtonMode::Lmb, MoveMode::Stand});
        Modes.push_back({ButtonMode::Lmb, MoveMode::Jump});
    }

    if (EffDist <= 1700.0f) {
        Modes.push_back({ButtonMode::LmbRmb, MoveMode::Stand});
        Modes.push_back({ButtonMode::LmbRmb, MoveMode::Jump});
    }
    if (EffDist <= 1100.0f) {
        Modes.push_back({ButtonMode::Rmb, MoveMode::Stand});
        Modes.push_back({ButtonMode::Rmb, MoveMode::Jump});
    }

    if (!StaticOnly) {
        if (EffDist <= 1750.0f) {
            Modes.push_back({ButtonMode::Lmb, MoveMode::WJump});
        }
        Modes.push_back({ButtonMode::Lmb, MoveMode::Run});
        Modes.push_back({ButtonMode::Lmb, MoveMode::RunJump});
        Modes.push_back({ButtonMode::LmbRmb, MoveMode::WJump});
        Modes.push_back({ButtonMode::LmbRmb, MoveMode::Run});
        Modes.push_back({ButtonMode::LmbRmb, MoveMode::RunJump});
        Modes.push_back({ButtonMode::Rmb, MoveMode::WJump});
        Modes.push_back({ButtonMode::Rmb, MoveMode::Run});
        Modes.push_back({ButtonMode::Rmb, MoveMode::RunJump});
    }

    return Modes;
}

// 2D/3D Halton quasi-random sequence in [0, 1] for deterministic warm-start.
[[nodiscard]] double RadicalInverse(int Index, int Base) noexcept {
    double Result = 0.0;
    double Factor = 1.0 / static_cast<double>(Base);
    int N = Index;
    while (N > 0) {
        Result += static_cast<double>(N % Base) * Factor;
        N /= Base;
        Factor /= static_cast<double>(Base);
    }
    return Result;
}
} // namespace

SmokeOptimizer::SmokeOptimizer(Vec3 Origin, Vec3 Target, OptimizerConfig Config) noexcept
    : m_Origin(Origin), m_Target(Target), m_Config(Config) {
    const float Dx = Target.X - Origin.X;
    const float Dy = Target.Y - Origin.Y;
    m_BaseYaw = NormalizeYaw(std::atan2(Dy, Dx) * kRadToDeg);

    const auto Modes = BuildModesForDistance(Origin, Target, Config.StaticOnly);
    m_ActiveModeCount = std::min(Modes.size(), m_Modes.size());
    for (std::size_t I = 0; I < m_ActiveModeCount; ++I) {
        m_Modes[I].Mode = Modes[I];
    }
    if (m_ActiveModeCount > 0) {
        m_Modes[0].Opened = true;
    }
}

std::size_t SmokeOptimizer::SelectModeIndex() noexcept {
    // Finish warm-start on any opened mode first.
    for (std::size_t I = 0; I < m_ActiveModeCount; ++I) {
        if (m_Modes[I].Opened &&
            static_cast<int>(m_Modes[I].Samples.size()) < m_Config.WarmStartPerMode) {
            return I;
        }
    }

    // Lazily open next mode if we've spent enough trials on current modes without hitting.
    std::size_t OpenedCount = 0;
    for (std::size_t I = 0; I < m_ActiveModeCount; ++I) {
        if (m_Modes[I].Opened) {
            ++OpenedCount;
        }
    }
    if (OpenedCount < m_ActiveModeCount &&
        m_TrialCount >= static_cast<int>(OpenedCount) * (m_Config.WarmStartPerMode + 8)) {
        m_Modes[OpenedCount].Opened = true;
        return OpenedCount;
    }

    // UCB1 over opened modes (reward = 1 - min(BestLoss, 2000) / 2000).
    std::size_t BestIdx = 0;
    double BestScore = -std::numeric_limits<double>::infinity();
    const double LogTotal = std::log(static_cast<double>(std::max(1, m_TrialCount)) + 1.0);

    for (std::size_t I = 0; I < m_ActiveModeCount; ++I) {
        if (!m_Modes[I].Opened) {
            continue;
        }
        const double N = static_cast<double>(std::max<std::size_t>(1, m_Modes[I].Samples.size()));
        const double ClampedLoss = std::min(m_Modes[I].BestLoss, 2000.0);
        const double Reward = 1.0 - (ClampedLoss / 2000.0);
        const double Score = Reward + 0.35 * std::sqrt(LogTotal / N);
        if (Score > BestScore) {
            BestScore = Score;
            BestIdx = I;
        }
    }
    return BestIdx;
}

Eigen::VectorXd SmokeOptimizer::EncodeSpec(const ThrowSpec& Spec) const noexcept {
    const int Dim = ModeUsesRunTicks(Spec.Mode.Move) ? 3 : 2;
    Eigen::VectorXd X(Dim);
    X(0) = (static_cast<double>(Spec.ViewAngle.Pitch) - kPitchMin) / (kPitchMax - kPitchMin);
    const double DeltaYaw = static_cast<double>(NormalizeYaw(Spec.ViewAngle.Yaw - m_BaseYaw));
    X(1) = (DeltaYaw + m_Config.YawMarginDeg) / (2.0 * m_Config.YawMarginDeg);
    if (Dim == 3) {
        X(2) = static_cast<double>(Spec.RunTicks) / static_cast<double>(kMaxRunTicks);
    }
    return X;
}

ThrowSpec SmokeOptimizer::DecodePoint(const Eigen::VectorXd& NormPoint,
                                      ThrowMode Mode) const noexcept {
    const double U0 = std::clamp(NormPoint(0), 0.0, 1.0);
    const double U1 = std::clamp(NormPoint(1), 0.0, 1.0);
    const float Pitch = static_cast<float>(kPitchMin + U0 * (kPitchMax - kPitchMin));
    const float DeltaYaw =
        static_cast<float>(-m_Config.YawMarginDeg + U1 * (2.0 * m_Config.YawMarginDeg));
    const float Yaw = NormalizeYaw(m_BaseYaw + DeltaYaw);

    int RunTicks = 0;
    if (ModeUsesRunTicks(Mode.Move) && NormPoint.size() >= 3) {
        RunTicks = static_cast<int>(std::lround(std::clamp(NormPoint(2), 0.0, 1.0) * kMaxRunTicks));
    }

    return ThrowSpec{m_Origin, Angle{Pitch, Yaw}, Mode, RunTicks};
}

ThrowSpec SmokeOptimizer::SuggestForMode(ModeState& State) noexcept {
    const int Dim = ModeUsesRunTicks(State.Mode.Move) ? 3 : 2;
    const int SampleCount = static_cast<int>(State.Samples.size());

    if (SampleCount < m_Config.WarmStartPerMode) {
        Eigen::VectorXd Point(Dim);
        const int SeqIdx = SampleCount + 1;
        Point(0) = RadicalInverse(SeqIdx, 2);
        Point(1) = RadicalInverse(SeqIdx, 3);
        if (Dim == 3) {
            Point(2) = RadicalInverse(SeqIdx, 5);
        }
        return DecodePoint(Point, State.Mode);
    }

    std::vector<double> LogLosses;
    LogLosses.reserve(State.Losses.size());
    for (double L : State.Losses) {
        LogLosses.push_back(std::log1p(std::max(0.0, L)));
    }

    if (!State.Gp.Fit(State.Samples, LogLosses)) {
        std::uniform_real_distribution<double> Dist(0.0, 1.0);
        Eigen::VectorXd Point(Dim);
        for (int D = 0; D < Dim; ++D) {
            Point(D) = Dist(m_Rng);
        }
        return DecodePoint(Point, State.Mode);
    }

    Eigen::VectorXd ModeBestX = State.Samples[0];
    double ModeBestY = LogLosses[0];
    for (std::size_t I = 1; I < LogLosses.size(); ++I) {
        if (LogLosses[I] < ModeBestY) {
            ModeBestY = LogLosses[I];
            ModeBestX = State.Samples[I];
        }
    }

    std::uniform_real_distribution<double> Uni(0.0, 1.0);
    Eigen::VectorXd BestCand = ModeBestX;
    double BestEi = -1.0;
    std::normal_distribution<double> LocalNoise(0.0, 0.08);

    for (int C = 0; C < kCandidatePoolSize; ++C) {
        Eigen::VectorXd Cand(Dim);
        if (C < kCandidatePoolSize / 2) {
            for (int D = 0; D < Dim; ++D) {
                Cand(D) = Uni(m_Rng);
            }
        } else {
            for (int D = 0; D < Dim; ++D) {
                Cand(D) = std::clamp(ModeBestX(D) + LocalNoise(m_Rng), 0.0, 1.0);
            }
        }
        const auto Pred = State.Gp.Predict(Cand);
        if (!Pred.has_value()) {
            continue;
        }
        const double Ei = ExpectedImprovement(*Pred, ModeBestY, 0.01);
        if (Ei > BestEi) {
            BestEi = Ei;
            BestCand = Cand;
        }
    }

    return DecodePoint(BestCand, State.Mode);
}

void SmokeOptimizer::QueueStabilityChecks() noexcept {
    m_StabilityQueue.clear();
    m_StabilityPassed = 0;
    m_StabilityObserved = 0;
    if (!m_BestResult.has_value() || m_BestResult->TimedOut) {
        m_Phase = SearchPhase::Done;
        return;
    }

    const ThrowSpec& Base = m_BestResult->Spec;
    const std::array<Angle, 4> Offsets = {{
        {kPerturbDeg, 0.0f},
        {-kPerturbDeg, 0.0f},
        {0.0f, kPerturbDeg},
        {0.0f, -kPerturbDeg},
    }};
    for (const auto& Off : Offsets) {
        ThrowSpec Perturbed = Base;
        Perturbed.ViewAngle.Pitch =
            std::clamp(Base.ViewAngle.Pitch + Off.Pitch, kPitchMin, kPitchMax);
        Perturbed.ViewAngle.Yaw = NormalizeYaw(Base.ViewAngle.Yaw + Off.Yaw);
        m_StabilityQueue.push_back(Perturbed);
    }
    m_Phase = SearchPhase::StabilityCheck;
}

std::optional<ThrowSpec> SmokeOptimizer::SuggestNext() noexcept {
    if (m_Phase == SearchPhase::Done) {
        return std::nullopt;
    }
    if (m_Phase == SearchPhase::StabilityCheck) {
        if (m_StabilityObserved >= static_cast<int>(m_StabilityQueue.size())) {
            m_Phase = SearchPhase::Done;
            return std::nullopt;
        }
        return m_StabilityQueue[static_cast<std::size_t>(m_StabilityObserved)];
    }

    m_LastModeIdx = SelectModeIndex();
    return SuggestForMode(m_Modes[m_LastModeIdx]);
}

void SmokeOptimizer::Observe(const TrialResult& Result) noexcept {
    if (m_Phase == SearchPhase::Done) {
        return;
    }

    if (m_Phase == SearchPhase::StabilityCheck) {
        ++m_StabilityObserved;
        if (!Result.TimedOut && Result.Loss <= m_Config.Tolerance * 1.5) {
            ++m_StabilityPassed;
        }
        if (m_StabilityObserved >= static_cast<int>(m_StabilityQueue.size())) {
            const int Total = static_cast<int>(m_StabilityQueue.size());
            m_StabilityReport =
                StabilityReport{m_StabilityPassed, Total, m_StabilityPassed == Total};
            m_Phase = SearchPhase::Done;
        }
        return;
    }

    ++m_TrialCount;
    auto& Mode = m_Modes[m_LastModeIdx];
    Mode.Samples.push_back(EncodeSpec(Result.Spec));
    // Cap timeout loss for GP numerical stability while preserving ordering.
    const double GpLoss = Result.TimedOut ? 2000.0 : std::min(Result.Loss, 2000.0);
    Mode.Losses.push_back(GpLoss);
    if (!Result.TimedOut && Result.Loss < Mode.BestLoss) {
        Mode.BestLoss = Result.Loss;
    }

    if (!Result.TimedOut &&
        (!m_BestResult.has_value() || m_BestResult->TimedOut || Result.Loss < m_BestResult->Loss)) {
        m_BestResult = Result;
    }

    if ((!Result.TimedOut && Result.Loss <= m_Config.Tolerance) ||
        m_TrialCount >= m_Config.Budget) {
        QueueStabilityChecks();
    }
}

} // namespace Smokes::Optimizer
