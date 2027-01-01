#include "Optimizer/SmokeOptimizer.hpp"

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
