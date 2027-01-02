#include "Common/Types.hpp"
#include "Map/MapGeometry.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <optional>
#include <vector>

namespace {

constexpr float kDegToRad = 0.01745329251994329577f;
constexpr float kTickDt = 1.0f / 64.0f;
constexpr int kMaxTicks = 64 * 10;

struct SimParams {
    float ThrowSpeed = 675.0f;
    float JumpVelZ = 301.993377f * 1.25f;
    float Gravity = 320.0f;
    float Elasticity = 0.45f;
    float TangentialScale = 0.45f; // 0.45 = uniform scale, 1.0 = preserve tangent
    float PitchOffsetDeg = 10.0f;
    float BloomSpeed = 20.0f;
};

struct RealLineup {
    const char* Name;
    Smokes::Vec3 StartFeet;
    Smokes::Angle Aim;
    Smokes::Vec3 ExpectedLand;
};

float Dot(Smokes::Vec3 A, Smokes::Vec3 B) noexcept {
    return A.X * B.X + A.Y * B.Y + A.Z * B.Z;
}

float Length(Smokes::Vec3 V) noexcept {
    return std::sqrt(Dot(V, V));
}

Smokes::Vec3 AngleToForward(float PitchDeg, float YawDeg) noexcept {
    const float Pitch = PitchDeg * kDegToRad;
    const float Yaw = YawDeg * kDegToRad;
    const float CosP = std::cos(Pitch);
    return {CosP * std::cos(Yaw), CosP * std::sin(Yaw), -std::sin(Pitch)};
}

std::optional<Smokes::Vec3> SimulateWithParams(const RealLineup& L, const SimParams& P,
                                               const Smokes::Map::MapGeometry& Geo) noexcept {
    float AdjPitch = L.Aim.Pitch;
    AdjPitch -= (90.0f - std::abs(AdjPitch)) * (P.PitchOffsetDeg / 90.0f);

    const Smokes::Vec3 Forward = AngleToForward(AdjPitch, L.Aim.Yaw);

    Smokes::Vec3 Pos{
        L.StartFeet.X + Forward.X * 16.0f,
        L.StartFeet.Y + Forward.Y * 16.0f,
        L.StartFeet.Z + 64.0f + Forward.Z * 16.0f,
    };

    Smokes::Vec3 Vel{
        Forward.X * P.ThrowSpeed,
        Forward.Y * P.ThrowSpeed,
        Forward.Z * P.ThrowSpeed + P.JumpVelZ,
    };

    for (int Tick = 0; Tick < kMaxTicks; ++Tick) {
        const Smokes::Vec3 NextPos{
            Pos.X + Vel.X * kTickDt,
            Pos.Y + Vel.Y * kTickDt,
            Pos.Z + Vel.Z * kTickDt - 0.5f * P.Gravity * kTickDt * kTickDt,
        };
        Vel.Z -= P.Gravity * kTickDt;

        const auto Hit = Geo.TraceHull(Pos, NextPos, 2.0f);
        Pos = Hit.EndPos;

        if (Hit.Fraction < 1.0f) {
            Pos.X += Hit.Normal.X * 0.1f;
            Pos.Y += Hit.Normal.Y * 0.1f;
            Pos.Z += Hit.Normal.Z * 0.1f;

            const float Vn = Dot(Vel, Hit.Normal);
            const Smokes::Vec3 VnVec{Hit.Normal.X * Vn, Hit.Normal.Y * Vn, Hit.Normal.Z * Vn};
            const Smokes::Vec3 VtVec{Vel.X - VnVec.X, Vel.Y - VnVec.Y, Vel.Z - VnVec.Z};

            Vel.X = VtVec.X * P.TangentialScale - VnVec.X * P.Elasticity;
            Vel.Y = VtVec.Y * P.TangentialScale - VnVec.Y * P.Elasticity;
            Vel.Z = VtVec.Z * P.TangentialScale - VnVec.Z * P.Elasticity;

            if (Hit.Normal.Z > 0.7f && Length(Vel) < P.BloomSpeed) {
                return Pos;
            }
        }
    }
    return std::nullopt;
}

double EvalParams(const SimParams& P, const std::vector<RealLineup>& Lineups,
                  const Smokes::Map::MapGeometry& Geo) noexcept {
    double Total = 0.0;
    for (const auto& L : Lineups) {
        const auto Land = SimulateWithParams(L, P, Geo);
        if (!Land.has_value()) {
            Total += 5000.0;
        } else {
            Total += Smokes::ComputeLoss(*Land, L.ExpectedLand);
        }
    }
    return Total / static_cast<double>(Lineups.size());
}

} // namespace

int main() {
    const auto GeoOpt =
        Smokes::Map::MapGeometry::LoadFromFile("d:/Projects/Smokes/maps/de_dust2.s2mg");
    if (!GeoOpt.has_value()) {
        std::cerr << "Failed to load de_dust2.s2mg\n";
        return 1;
    }
    const auto& Geo = *GeoOpt;

    const std::vector<RealLineup> Lineups = {
        {"T-Spawn -> Xbox",
         {-299.968750f, -1163.968750f, 77.683273f},
         {-12.143991f, 90.101135f},
         {-304.313599f, 1429.908203f, -27.968750f}},
        {"T-Spawn -> Long Doors",
         {-299.968750f, -1163.957153f, 77.682747f},
         {1.233176f, 57.401138f},
         {708.364624f, 563.221619f, 0.566403f}},
        {"Elevator -> Long Doors",
         {1004.971375f, 2379.968750f, 27.468996f},
         {-24.757597f, -102.124916f},
         {539.068115f, 650.853088f, 1.418089f}},
        {"Mid -> B-Site (-57.77)",
         {177.29f, 1413.95f, 0.53f},
         {-57.770f, 149.844f},
         {-1510.34f, 2385.80f, 0.51f}},
        {"Mid -> B-Site (-56.27)",
         {197.89f, 1473.16f, -0.29f},
         {-56.268f, 153.789f},
         {-1627.69f, 2359.84f, 1.60f}},
    };

    SimParams Best{};
    double BestErr = EvalParams(Best, Lineups, Geo);
    std::cout << "Initial avg err: " << BestErr << "u\n";

    // Coarse grid over ThrowSpeed, JumpVelZ, TangentialScale
    for (float Speed = 580.0f; Speed <= 780.0f; Speed += 25.0f) {
        for (float Jump = 200.0f; Jump <= 400.0f; Jump += 25.0f) {
            for (float Tang = 0.45f; Tang <= 0.90f; Tang += 0.15f) {
                SimParams Cand = Best;
                Cand.ThrowSpeed = Speed;
                Cand.JumpVelZ = Jump;
                Cand.TangentialScale = Tang;
                const double Err = EvalParams(Cand, Lineups, Geo);
                if (Err < BestErr) {
                    BestErr = Err;
                    Best = Cand;
                }
            }
        }
    }

    // Coordinate refinement
    float StepSpeed = 20.0f;
    float StepJump = 20.0f;
    float StepElast = 0.10f;
    float StepTang = 0.10f;
    float StepPitch = 2.0f;
    for (int Round = 0; Round < 6; ++Round) {
        auto Try = [&](SimParams Cand) {
            const double Err = EvalParams(Cand, Lineups, Geo);
            if (Err < BestErr) {
                BestErr = Err;
                Best = Cand;
            }
        };
        for (float D : {-1.0f, 1.0f}) {
            SimParams C = Best;
            C.ThrowSpeed += D * StepSpeed;
            Try(C);
            C = Best;
            C.JumpVelZ += D * StepJump;
            Try(C);
            C = Best;
            C.Elasticity = std::clamp(C.Elasticity + D * StepElast, 0.1f, 0.8f);
            Try(C);
            C = Best;
            C.TangentialScale = std::clamp(C.TangentialScale + D * StepTang, 0.2f, 0.98f);
            Try(C);
            C = Best;
            C.PitchOffsetDeg = std::clamp(C.PitchOffsetDeg + D * StepPitch, 0.0f, 15.0f);
            Try(C);
        }
        StepSpeed *= 0.5f;
        StepJump *= 0.5f;
        StepElast *= 0.5f;
        StepTang *= 0.5f;
        StepPitch *= 0.5f;
    }

    std::cout << "\nBest avg err: " << BestErr << "u\n"
              << "  ThrowSpeed=" << Best.ThrowSpeed << " JumpVelZ=" << Best.JumpVelZ
              << " Elasticity=" << Best.Elasticity << " TangentialScale=" << Best.TangentialScale
              << " PitchOffsetDeg=" << Best.PitchOffsetDeg << "\n";

    for (const auto& L : Lineups) {
        const auto Land = SimulateWithParams(L, Best, Geo);
        if (Land.has_value()) {
            std::cout << "  [" << L.Name << "] Sim=(" << Land->X << ", " << Land->Y << ", "
                      << Land->Z << ") Exp=(" << L.ExpectedLand.X << ", " << L.ExpectedLand.Y
                      << ", " << L.ExpectedLand.Z
                      << ") Err=" << Smokes::ComputeLoss(*Land, L.ExpectedLand) << "u\n";
        } else {
            std::cout << "  [" << L.Name << "] TIMEOUT\n";
        }
    }
    return 0;
}
