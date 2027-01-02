#include "LandmarkProbe.hpp"

#include <algorithm>
#include <cmath>

namespace Smokes::Audit {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kDegToRad = kPi / 180.0f;
constexpr float kMaxAimRayDist = 4096.0f;
constexpr float kDirectHitMaxDist = 2500.0f;
constexpr float kDepthJumpThreshold = 128.0f;
constexpr float kNormalDotThreshold = 0.85f;
constexpr float kStandAnchorMaxDist = 96.0f;

[[nodiscard]] Vec3 AngleToForward(Angle A) noexcept {
    const float PitchRad = A.Pitch * kDegToRad;
    const float YawRad = A.Yaw * kDegToRad;
    const float CosP = std::cos(PitchRad);
    return Vec3{
        CosP * std::cos(YawRad),
        CosP * std::sin(YawRad),
        -std::sin(PitchRad),
    };
}

[[nodiscard]] float Dot(Vec3 A, Vec3 B) noexcept {
    return A.X * B.X + A.Y * B.Y + A.Z * B.Z;
}

[[nodiscard]] bool IsEdgePair(const LandmarkCell& A, const LandmarkCell& B) noexcept {
    if (A.Hit != B.Hit) {
        return true; // Skybox <-> geometry silhouette boundary
    }
    if (!A.Hit) {
        return false;
    }
    if (std::fabs(A.Distance - B.Distance) > kDepthJumpThreshold) {
        return true; // Depth discontinuity (roof/ledge/pillar)
    }
    return Dot(A.Normal, B.Normal) < kNormalDotThreshold; // Corner / surface-normal crease
}

} // namespace

LandmarkReport ProbeAimLandmark(Vec3 EyeOrigin, Angle Aim,
                                const Optimizer::IWorldTracer& Tracer) noexcept {
    LandmarkReport Rep{};
    constexpr int kN = LandmarkReport::kGridSize;
    constexpr int kHalf = kN / 2;

    for (int Row = 0; Row < kN; ++Row) {
        const float DPitch = static_cast<float>(Row - kHalf);
        for (int Col = 0; Col < kN; ++Col) {
            const float DYaw = static_cast<float>(Col - kHalf);
            const Angle RayAng{
                std::clamp(Aim.Pitch + DPitch, -89.0f, 89.0f),
                NormalizeYaw(Aim.Yaw + DYaw),
            };
            const Vec3 Dir = AngleToForward(RayAng);
            const Vec3 End{
                EyeOrigin.X + Dir.X * kMaxAimRayDist,
                EyeOrigin.Y + Dir.Y * kMaxAimRayDist,
                EyeOrigin.Z + Dir.Z * kMaxAimRayDist,
            };
            const auto Hit = Tracer.TraceHull(EyeOrigin, End, 0.0f);
            auto& Cell = Rep.Grid[static_cast<std::size_t>(Row * kN + Col)];
            Cell.Hit = (Hit.Fraction < 0.999f);
            Cell.Distance = Cell.Hit ? (Hit.Fraction * kMaxAimRayDist) : kMaxAimRayDist;
            Cell.Normal = Hit.Normal;
        }
    }

    const auto& Center = Rep.Grid[static_cast<std::size_t>(kHalf * kN + kHalf)];
    Rep.DirectHit = Center.Hit && (Center.Distance <= kDirectHitMaxDist);
    Rep.DirectDist = Center.Distance;

    for (int Row = 0; Row < kN; ++Row) {
        for (int Col = 0; Col < kN; ++Col) {
            auto& Cell = Rep.Grid[static_cast<std::size_t>(Row * kN + Col)];
            const bool EdgeR =
                (Col + 1 < kN) &&
                IsEdgePair(Cell, Rep.Grid[static_cast<std::size_t>(Row * kN + Col + 1)]);
            const bool EdgeD =
                (Row + 1 < kN) &&
                IsEdgePair(Cell, Rep.Grid[static_cast<std::size_t>((Row + 1) * kN + Col)]);
            if (!EdgeR && !EdgeD) {
                continue;
            }
            Cell.IsEdge = true;
            ++Rep.EdgeCount;
            const float DP = static_cast<float>(Row - kHalf);
            const float DY = static_cast<float>(Col - kHalf);
            const float AngDist = std::sqrt(DP * DP + DY * DY);
            if (AngDist < Rep.MinLandmarkAngleDeg) {
                Rep.MinLandmarkAngleDeg = AngDist;
                Rep.HasLandmark = true;
            }
        }
    }

    if (Rep.DirectHit && !Rep.HasLandmark) {
        Rep.HasLandmark = true;
        Rep.MinLandmarkAngleDeg = 0.0f;
    }
    return Rep;
}

float ProbeStandAnchorDist(Vec3 FeetOrigin, const Optimizer::IWorldTracer& Tracer) noexcept {
    const Vec3 Start{FeetOrigin.X, FeetOrigin.Y, FeetOrigin.Z + 36.0f};
    float BestDist = 999.0f;
    for (int I = 0; I < 8; ++I) {
        const float Rad = static_cast<float>(I) * (kPi * 0.25f);
        const Vec3 End{
            Start.X + std::cos(Rad) * kStandAnchorMaxDist,
            Start.Y + std::sin(Rad) * kStandAnchorMaxDist,
            Start.Z,
        };
        const auto Hit = Tracer.TraceHull(Start, End, 0.0f);
        if (Hit.Fraction < 0.999f) {
            BestDist = std::min(BestDist, Hit.Fraction * kStandAnchorMaxDist);
        }
    }
    return BestDist;
}

} // namespace Smokes::Audit
