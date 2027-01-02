#include "Optimizer/GrenadeSim.hpp"

#include "Optimizer/ParallelSearch.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using Catch::Approx;
using namespace Smokes;
using namespace Smokes::Optimizer;

namespace {

class FlatFloorTracer final : public IWorldTracer {
public:
    [[nodiscard]] TraceHit TraceHull(Vec3 Start, Vec3 End,
                                     float HalfExtent) const noexcept override {
        if (End.Z < HalfExtent) {
            const float Dz = Start.Z - End.Z;
            const float Frac =
                (Dz > 1e-5f) ? std::clamp((Start.Z - HalfExtent) / Dz, 0.0f, 1.0f) : 0.0f;
            const Vec3 HitPos{
                Start.X + (End.X - Start.X) * Frac,
                Start.Y + (End.Y - Start.Y) * Frac,
                HalfExtent,
            };
            return TraceHit{HitPos, Vec3{0.0f, 0.0f, 1.0f}, Frac};
        }
        return TraceHit{End, Vec3{0.0f, 0.0f, 1.0f}, 1.0f};
    }
};

} // namespace

TEST_CASE("SimulateSmoke lands on flat floor and travels farther for LMB than RMB", "[Optimizer]") {
    FlatFloorTracer Tracer;

    ThrowSpec Lmb{};
    Lmb.Origin = Vec3{0.0f, 0.0f, 0.0f};
    Lmb.ViewAngle = Angle{-30.0f, 0.0f};
    Lmb.Mode = ThrowMode{ButtonMode::Lmb, MoveMode::Stand};

    ThrowSpec Rmb = Lmb;
    Rmb.Mode.Button = ButtonMode::Rmb;

    float FlightSec = 0.0f;
    const auto LandLmb = SimulateSmoke(Lmb, Tracer, &FlightSec);
    const auto LandRmb = SimulateSmoke(Rmb, Tracer);
    REQUIRE(LandLmb.has_value());
    REQUIRE(FlightSec > 0.5f);
    REQUIRE(FlightSec < 10.0f);
    REQUIRE(LandRmb.has_value());
    REQUIRE(LandLmb->X > LandRmb->X + 200.0f);
    REQUIRE(LandLmb->Z == Approx(2.0f).margin(0.1f));
}

TEST_CASE("RefineLineup tightens a coarse hit down to near-zero loss", "[Optimizer]") {
    FlatFloorTracer Tracer;
    ThrowSpec TrueSpec{};
    TrueSpec.Origin = Vec3{0.0f, 0.0f, 0.0f};
    TrueSpec.ViewAngle = Angle{-28.0f, 5.0f};
    TrueSpec.Mode = ThrowMode{ButtonMode::Lmb, MoveMode::Stand};
    const auto Target = SimulateSmoke(TrueSpec, Tracer);
    REQUIRE(Target.has_value());

    ThrowSpec Coarse = TrueSpec;
    Coarse.ViewAngle = Angle{-24.0f, 9.0f};
    const auto CoarseLand = SimulateSmoke(Coarse, Tracer);
    REQUIRE(CoarseLand.has_value());
    const TrialResult Initial{Coarse, CoarseLand, ComputeLoss(*CoarseLand, *Target), false};
    REQUIRE(Initial.Loss > 50.0);

    const TrialResult Refined = RefineLineup(Initial, *Target, Tracer, 40);
    REQUIRE(Refined.Loss < 10.0);
}

TEST_CASE("RefineLineup shifts fragile edge hit away from obstacle for stability", "[Optimizer]") {
    // Flat floor + wall at Y = 0 for X in [150, 350] so throws with Yaw <= 0.1 deg clip the wall.
    class EdgeWallTracer final : public IWorldTracer {
    public:
        [[nodiscard]] TraceHit TraceHull(Vec3 Start, Vec3 End,
                                         float HalfExtent) const noexcept override {
            TraceHit Best{End, Vec3{0.0f, 0.0f, 1.0f}, 1.0f};
            // Floor check
            if (End.Z < HalfExtent) {
                const float Dz = Start.Z - End.Z;
                const float Frac =
                    (Dz > 1e-5f) ? std::clamp((Start.Z - HalfExtent) / Dz, 0.0f, 1.0f) : 0.0f;
                if (Frac < Best.Fraction) {
                    Best = TraceHit{
                        {Start.X + (End.X - Start.X) * Frac, Start.Y + (End.Y - Start.Y) * Frac,
                         HalfExtent},
                        Vec3{0.0f, 0.0f, 1.0f},
                        Frac,
                    };
                }
            }
            // Wall at Y <= 0 for X in [150, 350]
            if (Start.Y > 0.0f && End.Y <= 0.0f) {
                const float Dy = Start.Y - End.Y;
                const float Frac = (Dy > 1e-5f) ? std::clamp(Start.Y / Dy, 0.0f, 1.0f) : 0.0f;
                const float HitX = Start.X + (End.X - Start.X) * Frac;
                if (HitX >= 150.0f && HitX <= 350.0f && Frac < Best.Fraction) {
                    Best = TraceHit{
                        {HitX, 0.0f, Start.Z + (End.Z - Start.Z) * Frac},
                        Vec3{0.0f, 1.0f, 0.0f},
                        Frac,
                    };
                }
            }
            return Best;
        }
    };

    EdgeWallTracer Tracer;
    // Target is right at the wall edge: Yaw = -0.78 deg lands with 0.0u loss,
    // but -0.2 deg yaw (-0.98 deg) clips the wall at Y=0 and fails!
    // Shifting slightly to Yaw = -0.5 deg stays well within 25u AND passes 4/4 stability.
    ThrowSpec EdgeSpec{};
    EdgeSpec.Origin = Vec3{0.0f, 5.0f, 0.0f};
    EdgeSpec.ViewAngle = Angle{-28.0f, -0.78f};
    EdgeSpec.Mode = ThrowMode{ButtonMode::Lmb, MoveMode::Stand};
    const auto Target = SimulateSmoke(EdgeSpec, Tracer);
    REQUIRE(Target.has_value());

    // Verify EdgeSpec itself is fragile (at least one +-0.2 deg neighbor fails > 37.5u).
    ThrowSpec FragileCheck = EdgeSpec;
    FragileCheck.ViewAngle.Yaw -= 0.2f;
    const auto FragileLand = SimulateSmoke(FragileCheck, Tracer);
    REQUIRE((!FragileLand.has_value() || ComputeLoss(*FragileLand, *Target) > 37.5));

    const TrialResult Initial{EdgeSpec, Target, 0.0, false};
    const TrialResult Refined = RefineLineup(Initial, *Target, Tracer, 40);
    // All 4 +-0.2 deg perturbations should pass within 25u * 1.5 = 37.5u.
    const Angle Offs[4] = {{0.2f, 0.0f}, {-0.2f, 0.0f}, {0.0f, 0.2f}, {0.0f, -0.2f}};
    int Passed = 0;
    for (const auto& Off : Offs) {
        ThrowSpec P = Refined.Spec;
        P.ViewAngle.Pitch += Off.Pitch;
        P.ViewAngle.Yaw = NormalizeYaw(P.ViewAngle.Yaw + Off.Yaw);
        if (const auto L = SimulateSmoke(P, Tracer);
            L.has_value() && ComputeLoss(*L, *Target) <= 37.5) {
            ++Passed;
        }
    }
    REQUIRE(Refined.Loss <= 25.0);
    REQUIRE(Passed == 4);
}

TEST_CASE("SimulateSmoke mode ordering: LMB > LMB+RMB > RMB and Jump > Stand", "[Optimizer][Physics]") {
    FlatFloorTracer Tracer;
    auto RunMode = [&](ButtonMode Btn, MoveMode Move) {
        ThrowSpec Spec{};
        Spec.Origin = Vec3{0.0f, 0.0f, 0.0f};
        Spec.ViewAngle = Angle{-25.0f, 0.0f};
        Spec.Mode = ThrowMode{Btn, Move};
        Spec.RunTicks = (Move == MoveMode::Run || Move == MoveMode::RunJump) ? 16 : 0;
        const auto Land = SimulateSmoke(Spec, Tracer);
        REQUIRE(Land.has_value());
        return Land->X;
    };

    const float RmbStand = RunMode(ButtonMode::Rmb, MoveMode::Stand);
    const float MidStand = RunMode(ButtonMode::LmbRmb, MoveMode::Stand);
    const float LmbStand = RunMode(ButtonMode::Lmb, MoveMode::Stand);
    const float LmbJump = RunMode(ButtonMode::Lmb, MoveMode::Jump);
    const float LmbWJump = RunMode(ButtonMode::Lmb, MoveMode::WJump);

    REQUIRE(RmbStand < MidStand);
    REQUIRE(MidStand < LmbStand);
    REQUIRE(LmbStand < LmbJump);
    REQUIRE(LmbJump < LmbWJump);
}

TEST_CASE("SimulateSmoke rebounds cleanly off vertical wall without tunneling", "[Optimizer][Physics]") {
    class WallAt300Tracer final : public IWorldTracer {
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
            const float WallX = 300.0f - HalfExtent;
            if (Start.X < WallX && End.X >= WallX) {
                const float Dx = End.X - Start.X;
                const float Frac = (Dx > 1e-5f) ? std::clamp((WallX - Start.X) / Dx, 0.0f, 1.0f) : 0.0f;
                if (Frac < Best.Fraction) {
                    Best = TraceHit{{WallX, Start.Y + (End.Y - Start.Y) * Frac,
                                     Start.Z + (End.Z - Start.Z) * Frac},
                                    Vec3{-1.0f, 0.0f, 0.0f},
                                    Frac};
                }
            }
            return Best;
        }
    };

    WallAt300Tracer Tracer;
    ThrowSpec Spec{};
    Spec.Origin = Vec3{0.0f, 0.0f, 0.0f};
    Spec.ViewAngle = Angle{-15.0f, 0.0f};
    Spec.Mode = ThrowMode{ButtonMode::Lmb, MoveMode::Stand};

    const auto Land = SimulateSmoke(Spec, Tracer);
    REQUIRE(Land.has_value());
    REQUIRE(Land->X < 300.0f);
    REQUIRE(Land->Z == Approx(2.0f).margin(0.5f));
}

TEST_CASE("SampleWalkableOrigins rejects spots within +-20u of a wall", "[Optimizer][Physics]") {
    class WallAtZeroXTracer final : public IWorldTracer {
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
            if (Start.X > 0.0f && End.X <= 0.0f) {
                const float Dx = Start.X - End.X;
                const float Frac = (Dx > 1e-5f) ? std::clamp(Start.X / Dx, 0.0f, 1.0f) : 0.0f;
                if (Frac < Best.Fraction) {
                    Best = TraceHit{{0.0f, Start.Y + (End.Y - Start.Y) * Frac,
                                     Start.Z + (End.Z - Start.Z) * Frac},
                                    Vec3{1.0f, 0.0f, 0.0f},
                                    Frac};
                }
            }
            return Best;
        }
    };

    WallAtZeroXTracer Tracer;
    const auto Spots = SampleWalkableOrigins(Vec3{5.0f, 0.0f, 0.0f}, Tracer, 120.0f);
    REQUIRE_FALSE(Spots.empty());
    for (const auto& S : Spots) {
        REQUIRE(S.X >= 19.5f);
    }
}
