#include "Common/Types.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using Catch::Approx;
using namespace Smokes;

TEST_CASE("ComputeLoss uses XY Euclidean distance plus 1.5x Z penalty", "[Types]") {
    const Vec3 Target{10.0f, 20.0f, 30.0f};
    const Vec3 Landing{13.0f, 24.0f, 34.0f}; // dx=3, dy=4 (hypot=5), dz=4 (penalty=6) -> 11
    REQUIRE(ComputeLoss(Landing, Target) == Approx(11.0));
}

TEST_CASE("NormalizeYaw wraps angles cleanly into [-180, 180]", "[Types]") {
    REQUIRE(NormalizeYaw(190.0f) == Approx(-170.0f));
    REQUIRE(NormalizeYaw(-190.0f) == Approx(170.0f));
    REQUIRE(NormalizeYaw(180.0f) == Approx(180.0f));
    REQUIRE(NormalizeYaw(-180.0f) == Approx(-180.0f));
    REQUIRE(NormalizeYaw(0.0f) == Approx(0.0f));
    REQUIRE(NormalizeYaw(540.0f) == Approx(180.0f));
}
