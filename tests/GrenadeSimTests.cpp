#include "Optimizer/GrenadeSim.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using Catch::Approx;
using namespace Smokes;
using namespace Smokes::Optimizer;

namespace {

class FlatFloorTracer final : public IWorldTracer {
public:
    [[nodiscard]] TraceHit TraceHull(
        Vec3 Start,
        Vec3 End,
        float HalfExtent) const noexcept override {
        if (End.Z < HalfExtent) {
            const float Dz = Start.Z - End.Z;
            const float Frac = (Dz > 1e-5f) ? std::clamp((Start.Z - HalfExtent) / Dz, 0.0f, 1.0f) : 0.0f;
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

    const auto LandLmb = SimulateSmoke(Lmb, Tracer);
    const auto LandRmb = SimulateSmoke(Rmb, Tracer);
    REQUIRE(LandLmb.has_value());
    REQUIRE(LandRmb.has_value());
    REQUIRE(LandLmb->X > LandRmb->X + 200.0f);
    REQUIRE(LandLmb->Z == Approx(2.0f).margin(0.1f));
}
