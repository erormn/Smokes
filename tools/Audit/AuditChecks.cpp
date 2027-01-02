#include "AuditChecks.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace Smokes::Audit {
namespace {

[[nodiscard]] double Halton(int Index, int Base) noexcept {
    double Result = 0.0;
    double Fraction = 1.0;
    int I = Index;
    while (I > 0) {
        Fraction /= static_cast<double>(Base);
        Result += Fraction * static_cast<double>(I % Base);
        I /= Base;
    }
    return Result;
}

[[nodiscard]] std::string Fmt1(double Val) {
    std::ostringstream Os;
    Os << std::fixed << std::setprecision(1) << Val;
    return Os.str();
}

class AccuracyCheck final : public IAuditCheck {
public:
    [[nodiscard]] std::string_view Name() const noexcept override { return "Accuracy"; }

    [[nodiscard]] CheckResult Evaluate(const AuditContext& Ctx) const override {
        if (Ctx.Best.TimedOut || !Ctx.Best.DetonationPos.has_value()) {
            return {CheckStatus::Fail, 0, "Timed out", "Simulation did not detonate"};
        }
        if (Ctx.Tracer != nullptr) {
            const auto Replay = Optimizer::SimulateSmoke(Ctx.Best.Spec, *Ctx.Tracer);
            if (!Replay.has_value() || ComputeLoss(*Replay, *Ctx.Best.DetonationPos) > 0.01) {
                return {CheckStatus::Fail, 0, "Non-deterministic", "Replay diverged from cached landing"};
            }
        }
        const double Loss = Ctx.Best.Loss;
        if (Loss > Ctx.Tolerance) {
            return {CheckStatus::Fail, 0, Fmt1(Loss) + "u > tol",
                    "Exceeds tolerance " + Fmt1(Ctx.Tolerance) + "u"};
        }
        if (Loss > Ctx.Tolerance * 0.6) {
            return {CheckStatus::Warn, 70, Fmt1(Loss) + "u (edge)",
                    "Within tolerance but > 60% of limit"};
        }
        const int Score = std::clamp(static_cast<int>(100.0 - (Loss / Ctx.Tolerance) * 40.0), 60, 100);
        return {CheckStatus::Pass, Score, Fmt1(Loss) + "u", "Deterministic tight hit"};
    }
};

class RobustnessCheck final : public IAuditCheck {
public:
    [[nodiscard]] std::string_view Name() const noexcept override { return "Robustness"; }

    [[nodiscard]] CheckResult Evaluate(const AuditContext& Ctx) const override {
        const double Pct = Ctx.Robustness.HitProbability * 100.0;
        const int Score = std::clamp(static_cast<int>(std::lround(Pct)), 0, 100);
        const std::string Summary = Fmt1(Pct) + "% P(hit)";
        const std::string Detail = "QMC 64-sample (±0.5deg aim, ±4u pos), P90=" +
                                   Fmt1(Ctx.Robustness.P90Loss) + "u";
        if (Ctx.Robustness.HitProbability < 0.50) {
            return {CheckStatus::Fail, Score, Summary, Detail};
        }
        if (Ctx.Robustness.HitProbability < 0.80) {
            return {CheckStatus::Warn, Score, Summary, Detail};
        }
        return {CheckStatus::Pass, Score, Summary, Detail};
    }
};

class StandVsJumpCheck final : public IAuditCheck {
public:
    [[nodiscard]] std::string_view Name() const noexcept override { return "StandVsJump"; }

    [[nodiscard]] CheckResult Evaluate(const AuditContext& Ctx) const override {
        if (Ctx.Best.Spec.Mode.Move == MoveMode::Stand) {
            return {CheckStatus::Pass, 100, "Stand", "Uses simplest standing execution"};
        }
        if (Ctx.AllCandidates == nullptr || Ctx.Tracer == nullptr) {
            return {CheckStatus::Pass, 85, MoveLabel(Ctx.Best.Spec.Mode.Move),
                    "No alternative candidate pool provided"};
        }
        for (const auto& Cand : *Ctx.AllCandidates) {
            if (Cand.TimedOut || Cand.Spec.Mode.Move != MoveMode::Stand) {
                continue;
            }
            if (Cand.Loss > Ctx.Tolerance) {
                continue;
            }
            const auto StandRob = ComputeRobustness(Cand.Spec, Ctx.Item.Target, *Ctx.Tracer, Ctx.Tolerance);
            if (StandRob.HitProbability >= 0.75) {
                return {CheckStatus::Warn, 55, "Unnecessary " + std::string(MoveLabel(Ctx.Best.Spec.Mode.Move)),
                        "Stand alternative exists: Loss=" + Fmt1(Cand.Loss) + "u, P(hit)=" +
                            Fmt1(StandRob.HitProbability * 100.0) + "%"};
            }
        }
        return {CheckStatus::Pass, 90, std::string(MoveLabel(Ctx.Best.Spec.Mode.Move)) + " needed",
                "No robust Stand alternative found"};
    }
};

class AimLandmarkCheck final : public IAuditCheck {
public:
    [[nodiscard]] std::string_view Name() const noexcept override { return "AimLandmark"; }

    [[nodiscard]] CheckResult Evaluate(const AuditContext& Ctx) const override {
        const auto& L = Ctx.Landmark;
        if (!L.HasLandmark) {
            return {CheckStatus::Warn, 30, "Empty sky",
                    "No object/edge within ±4deg of crosshair"};
        }
        if (L.MinLandmarkAngleDeg > 2.5f) {
            return {CheckStatus::Warn, 55, Fmt1(L.MinLandmarkAngleDeg) + "deg to edge",
                    "Crosshair is far from nearest visual edge (>2.5deg)"};
        }
        const int Score = std::clamp(static_cast<int>(100.0f - L.MinLandmarkAngleDeg * 15.0f), 65, 100);
        const std::string Summary = L.DirectHit
                                        ? ("On object (" + Fmt1(L.DirectDist) + "u)")
                                        : (Fmt1(L.MinLandmarkAngleDeg) + "deg to edge");
        return {CheckStatus::Pass, Score, Summary,
                "Edges=" + std::to_string(L.EdgeCount) + ", StandAnchor=" +
                    (L.StandAnchorDist <= 96.0f ? Fmt1(L.StandAnchorDist) + "u" : "open")};
    }
};

class FlightTimeCheck final : public IAuditCheck {
public:
    [[nodiscard]] std::string_view Name() const noexcept override { return "FlightTime"; }

    [[nodiscard]] CheckResult Evaluate(const AuditContext& Ctx) const override {
        const float T = Ctx.Best.FlightSeconds;
        if (T <= 4.5f) {
            return {CheckStatus::Pass, 100, Fmt1(T) + "s", "Fast practical execute"};
        }
        if (T <= 6.5f) {
            return {CheckStatus::Pass, 80, Fmt1(T) + "s", "Medium arc"};
        }
        return {CheckStatus::Warn, 50, Fmt1(T) + "s (slow)", "High-arc mortar (>6.5s)"};
    }
};

} // namespace

void CheckRegistry::Add(std::unique_ptr<IAuditCheck> Check) {
    if (Check != nullptr) {
        Checks_.push_back(std::move(Check));
    }
}

std::vector<NamedCheckResult> CheckRegistry::RunAll(const AuditContext& Ctx) const {
    std::vector<NamedCheckResult> Out;
    Out.reserve(Checks_.size());
    for (const auto& Check : Checks_) {
        Out.push_back({std::string(Check->Name()), Check->Evaluate(Ctx)});
    }
    return Out;
}

RobustnessReport ComputeRobustness(const ThrowSpec& Spec, Vec3 Target,
                                   const Optimizer::IWorldTracer& Tracer,
                                   double Tolerance) noexcept {
    RobustnessReport Rep{};
    const double HitLimit = Tolerance * 1.5;

    std::vector<double> Losses;
    Losses.reserve(RobustnessReport::kQmcSamples);
    int Hits = 0;
    double SumLoss = 0.0;

    for (int I = 1; I <= RobustnessReport::kQmcSamples; ++I) {
        const float DPitch = static_cast<float>((Halton(I, 2) - 0.5) * 1.0); // [-0.5, +0.5] deg
        const float DYaw = static_cast<float>((Halton(I, 3) - 0.5) * 1.0);   // [-0.5, +0.5] deg
        const float DX = static_cast<float>((Halton(I, 5) - 0.5) * 8.0);     // [-4, +4] u
        const float DY = static_cast<float>((Halton(I, 7) - 0.5) * 8.0);     // [-4, +4] u

        ThrowSpec P = Spec;
        P.ViewAngle.Pitch = std::clamp(P.ViewAngle.Pitch + DPitch, -85.0f, 8.0f);
        P.ViewAngle.Yaw = NormalizeYaw(P.ViewAngle.Yaw + DYaw);
        P.Origin.X += DX;
        P.Origin.Y += DY;

        const auto Land = Optimizer::SimulateSmoke(P, Tracer);
        const double Loss = Land.has_value() ? ComputeLoss(*Land, Target) : kTimeoutLoss;
        if (Loss <= HitLimit) {
            ++Hits;
        }
        Losses.push_back(Loss);
        SumLoss += Loss;
    }

    Rep.HitProbability = static_cast<double>(Hits) / static_cast<double>(RobustnessReport::kQmcSamples);
    Rep.MeanLoss = SumLoss / static_cast<double>(RobustnessReport::kQmcSamples);
    std::sort(Losses.begin(), Losses.end());
    const std::size_t P90Idx = std::min<std::size_t>(
        Losses.size() - 1, static_cast<std::size_t>(static_cast<double>(Losses.size()) * 0.90));
    Rep.P90Loss = Losses[P90Idx];

    constexpr float kOffsets[RobustnessReport::kHeatmapSize] = {-1.0f, -0.5f, 0.0f, 0.5f, 1.0f};
    for (int R = 0; R < RobustnessReport::kHeatmapSize; ++R) {
        for (int C = 0; C < RobustnessReport::kHeatmapSize; ++C) {
            ThrowSpec P = Spec;
            P.ViewAngle.Pitch = std::clamp(P.ViewAngle.Pitch + kOffsets[R], -85.0f, 8.0f);
            P.ViewAngle.Yaw = NormalizeYaw(P.ViewAngle.Yaw + kOffsets[C]);
            const auto Land = Optimizer::SimulateSmoke(P, Tracer);
            Rep.AimHeatmap[static_cast<std::size_t>(R * RobustnessReport::kHeatmapSize + C)] =
                Land.has_value() ? ComputeLoss(*Land, Target) : kTimeoutLoss;
        }
    }
    return Rep;
}

CheckRegistry CreateDefaultCheckRegistry() {
    CheckRegistry Reg;
    Reg.Add(std::make_unique<AccuracyCheck>());
    Reg.Add(std::make_unique<RobustnessCheck>());
    Reg.Add(std::make_unique<StandVsJumpCheck>());
    Reg.Add(std::make_unique<AimLandmarkCheck>());
    Reg.Add(std::make_unique<FlightTimeCheck>());
    return Reg;
}

} // namespace Smokes::Audit
