#include "Optimizer/ParallelSearch.hpp"
#include "Optimizer/SmokeOptimizer.hpp"

#include <atomic>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>

using Catch::Approx;
using namespace Smokes;
using namespace Smokes::Optimizer;

namespace {

TrialResult SimulateThrow(const ThrowSpec& Spec, const Vec3& Target) {
    // Synthetic ground truth: Lmb+Stand at pitch=-30, yaw=0 lands directly on Target.
    const double PitchErr = static_cast<double>(Spec.ViewAngle.Pitch) - (-30.0);
    const double YawErr = static_cast<double>(Spec.ViewAngle.Yaw) - 0.0;
    double ModeOffset = 0.0;
    if (Spec.Mode.Button != ButtonMode::Lmb || Spec.Mode.Move != MoveMode::Stand) {
        ModeOffset = 250.0;
    }
    const float LandX = Target.X + static_cast<float>(PitchErr * 8.0 + ModeOffset);
    const float LandY = Target.Y + static_cast<float>(YawErr * 8.0);
    const float LandZ = Target.Z;
    const Vec3 Landing{LandX, LandY, LandZ};
    return TrialResult{Spec, Landing, ComputeLoss(Landing, Target), false};
}

} // namespace

TEST_CASE("SmokeOptimizer converges on synthetic target and runs 4-point stability check",
          "[Optimizer]") {
    const Vec3 Origin{0.0f, 0.0f, 0.0f};
    const Vec3 Target{1000.0f, 0.0f, 0.0f}; // base_yaw = 0
    OptimizerConfig Cfg{};
    Cfg.Tolerance = 25.0;
    Cfg.Budget = 150;
    Cfg.WarmStartPerMode = 4;

    SmokeOptimizer Opt(Origin, Target, Cfg);

    int StabilityThrows = 0;
    while (Opt.GetPhase() != SearchPhase::Done) {
        const auto Next = Opt.SuggestNext();
        REQUIRE(Next.has_value());
        if (Opt.GetPhase() == SearchPhase::StabilityCheck) {
            ++StabilityThrows;
        }
        Opt.Observe(SimulateThrow(*Next, Target));
    }

    const auto Best = Opt.GetBestResult();
    REQUIRE(Best.has_value());
    REQUIRE(Best->Loss <= Cfg.Tolerance);
    REQUIRE(Opt.GetTrialCount() < Cfg.Budget);
    REQUIRE(StabilityThrows == 4);

    const auto Stability = Opt.GetStabilityReport();
    REQUIRE(Stability.has_value());
    REQUIRE(Stability->Total == 4);
    REQUIRE(Stability->Passed == 4);
    REQUIRE(Stability->IsStable);
}

TEST_CASE("SmokeOptimizer wraps yaw cleanly across +-180 degrees", "[Optimizer]") {
    const Vec3 Origin{0.0f, 0.0f, 0.0f};
    const Vec3 Target{-1000.0f, 10.0f, 0.0f}; // base_yaw ~ 179.4 deg
    SmokeOptimizer Opt(Origin, Target);

    for (int I = 0; I < 10; ++I) {
        const auto Next = Opt.SuggestNext();
        REQUIRE(Next.has_value());
        REQUIRE(Next->ViewAngle.Yaw >= -180.0f);
        REQUIRE(Next->ViewAngle.Yaw <= 180.0f);
        Opt.Observe(TrialResult{*Next, std::nullopt, kTimeoutLoss, true});
    }
    REQUIRE(Opt.GetTrialCount() == 10);
}

TEST_CASE("SmokeOptimizer prioritizes LMB+Jump and enables WJump at long range", "[Optimizer]") {
    const Vec3 Origin{0.0f, 0.0f, 0.0f};
    const Vec3 Target{2300.0f, 0.0f, 0.0f};
    OptimizerConfig Cfg{};
    Cfg.Budget = 60;
    Cfg.StaticOnly = true;

    SmokeOptimizer Opt(Origin, Target, Cfg);
    const auto First = Opt.SuggestNext();
    REQUIRE(First.has_value());
    REQUIRE(First->Mode.Button == ButtonMode::Lmb);
    REQUIRE(First->Mode.Move == MoveMode::Jump);
    Opt.Observe(TrialResult{*First, Vec3{1800.0f, 0.0f, 0.0f}, 500.0, false});

    bool SawWJump = false;
    bool SawRmb = false;
    for (int I = 1; I < 40; ++I) {
        const auto Next = Opt.SuggestNext();
        REQUIRE(Next.has_value());
        if (Next->Mode.Button == ButtonMode::Lmb && Next->Mode.Move == MoveMode::WJump) {
            SawWJump = true;
        }
        if (Next->Mode.Button == ButtonMode::Rmb || Next->Mode.Button == ButtonMode::LmbRmb) {
            SawRmb = true;
        }
        Opt.Observe(TrialResult{*Next, Vec3{1800.0f, 0.0f, 0.0f}, 500.0, false});
    }
    REQUIRE(SawWJump);
    REQUIRE_FALSE(SawRmb);
}

TEST_CASE("RunParallelSearch finds walkable nearby origin when center is blocked", "[Optimizer]") {
    // Flat floor at Z=0 + a tall pillar directly in front of Center (0, 0) at X=60, Y in [-25, 25]
    // so throwing from (0, 0) toward (700, 0, 0) is blocked, while stepping sideways to Y=+-48u
    // has a clean shot!
    class PillarBlockTracer final : public IWorldTracer {
    public:
        [[nodiscard]] TraceHit TraceHull(Vec3 Start, Vec3 End,
                                         float HalfExtent) const noexcept override {
            TraceHit Best{End, Vec3{0.0f, 0.0f, 1.0f}, 1.0f};
            if (End.Z < HalfExtent) {
                const float Dz = Start.Z - End.Z;
                const float Frac =
                    (Dz > 1e-5f) ? std::clamp((Start.Z - HalfExtent) / Dz, 0.0f, 1.0f) : 0.0f;
                if (Frac < Best.Fraction) {
                    Best = TraceHit{{Start.X + (End.X - Start.X) * Frac,
                                     Start.Y + (End.Y - Start.Y) * Frac, HalfExtent},
                                    Vec3{0.0f, 0.0f, 1.0f},
                                    Frac};
                }
            }
            // Tall pillar at X=60, Y in [-25, 25], Z in [0, 600]
            if (Start.X < 60.0f && End.X >= 60.0f) {
                const float Dx = End.X - Start.X;
                const float Frac =
                    (Dx > 1e-5f) ? std::clamp((60.0f - Start.X) / Dx, 0.0f, 1.0f) : 0.0f;
                const float HitY = Start.Y + (End.Y - Start.Y) * Frac;
                const float HitZ = Start.Z + (End.Z - Start.Z) * Frac;
                if (HitY >= -25.0f && HitY <= 25.0f && HitZ >= 0.0f && HitZ <= 600.0f &&
                    Frac < Best.Fraction) {
                    Best = TraceHit{{60.0f, HitY, HitZ}, Vec3{-1.0f, 0.0f, 0.0f}, Frac};
                }
            }
            return Best;
        }
    };

    PillarBlockTracer Tracer;
    ParallelSearchConfig Cfg{};
    Cfg.Tolerance = 30.0;
    Cfg.BudgetPerSpot = 120;
    Cfg.SpotRadius = 80.0f;
    Cfg.WorkerCount = 4;
    std::atomic<bool> Cancel{false};

    const auto Res =
        RunParallelSearch(Vec3{0.0f, 0.0f, 0.0f}, Vec3{700.0f, 0.0f, 0.0f}, Tracer, Cfg, Cancel);
    REQUIRE(Res.SpotsSearched >= 5);
    REQUIRE(!Res.TopCandidates.empty());
    REQUIRE(Res.TopCandidates[0].Loss <= Cfg.Tolerance);
}
