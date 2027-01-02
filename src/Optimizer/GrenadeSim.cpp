#include "Optimizer/GrenadeSim.hpp"

#include "Map/MapGeometry.hpp"

#include <algorithm>
#include <cmath>

namespace Smokes::Optimizer {

namespace {
constexpr float kDegToRad = 0.01745329251994329577f;
constexpr float kTickDt = 1.0f / 64.0f;
constexpr int kMaxTicks = 64 * 10;
constexpr float kGravity = 800.0f * 0.4f; // sv_gravity * 0.4
constexpr float kEyeHeight = 64.0f;
constexpr float kThrowSpeed = 675.0f;      // Exact CS2 CBaseCSGrenade: clamp(750 * 0.9, 15, 750)
constexpr float kJumpVelZ = 301.993377f; // Exact CS2 sv_jump_impulse (applied directly, no 1.25x)
constexpr float kElasticity = 0.45f;     // Exact CS2 default surface elasticity
constexpr float kTangentialScale = 0.45f;
constexpr float kBounceNormalScale = kTangentialScale + kElasticity;
constexpr float kHullHalfExtent = 2.0f;
constexpr float kBloomSpeedThreshold = 20.0f;
constexpr float kBloomSpeedSq = kBloomSpeedThreshold * kBloomSpeedThreshold;
constexpr float kPitchOffsetDeg = 10.0f;

[[nodiscard]] inline float Dot(Vec3 A, Vec3 B) noexcept {
    return A.X * B.X + A.Y * B.Y + A.Z * B.Z;
}

[[nodiscard]] inline Vec3 AngleToForward(float PitchDeg, float YawDeg) noexcept {
    const float Pitch = PitchDeg * kDegToRad;
    const float Yaw = YawDeg * kDegToRad;
    const float CosP = std::cos(Pitch);
    return Vec3{CosP * std::cos(Yaw), CosP * std::sin(Yaw), -std::sin(Pitch)};
}

template <typename TracerT>
[[nodiscard]] std::optional<Vec3> SimulateSmokeImpl(const ThrowSpec& Spec, const TracerT& Tracer,
                                                    float* OutFlightSeconds) noexcept {
    if (OutFlightSeconds != nullptr) {
        *OutFlightSeconds = 0.0f;
    }
    float Ratio = 1.0f;
    if (Spec.Mode.Button == ButtonMode::LmbRmb) {
        Ratio = 0.5f;
    } else if (Spec.Mode.Button == ButtonMode::Rmb) {
        Ratio = 0.0f;
    }
    const float Strength = 0.3f + 0.7f * Ratio;
    const float ThrowSpeed = kThrowSpeed * Strength;

    float AdjPitch = Spec.ViewAngle.Pitch;
    AdjPitch -= (90.0f - std::abs(AdjPitch)) * (kPitchOffsetDeg / 90.0f);

    const Vec3 Forward = AngleToForward(AdjPitch, Spec.ViewAngle.Yaw);
    const float YawRad = Spec.ViewAngle.Yaw * kDegToRad;
    const Vec3 ForwardXY{std::cos(YawRad), std::sin(YawRad), 0.0f};

    Vec3 PlayerVel{};
    if (Spec.Mode.Move == MoveMode::Jump || Spec.Mode.Move == MoveMode::WJump ||
        Spec.Mode.Move == MoveMode::RunJump) {
        PlayerVel.Z = kJumpVelZ;
    }
    if (Spec.Mode.Move == MoveMode::WJump) {
        PlayerVel.X = ForwardXY.X * 245.0f;
        PlayerVel.Y = ForwardXY.Y * 245.0f;
    } else if (Spec.Mode.Move == MoveMode::Run || Spec.Mode.Move == MoveMode::RunJump) {
        const float Ramp = std::clamp(static_cast<float>(Spec.RunTicks) / 16.0f, 0.25f, 1.0f);
        PlayerVel.X = ForwardXY.X * 245.0f * Ramp;
        PlayerVel.Y = ForwardXY.Y * 245.0f * Ramp;
    }

    // Approximate player displacement during run-up before release (wall-checked).
    Vec3 ThrowOrigin = Spec.Origin;
    if (Spec.Mode.Move == MoveMode::Run || Spec.Mode.Move == MoveMode::RunJump) {
        const float RunTime = static_cast<float>(Spec.RunTicks) * kTickDt;
        const Vec3 Delta{PlayerVel.X * RunTime * 0.7f, PlayerVel.Y * RunTime * 0.7f, 0.0f};
        const Vec3 ChestStart{Spec.Origin.X, Spec.Origin.Y, Spec.Origin.Z + 36.0f};
        const Vec3 ChestEnd{ChestStart.X + Delta.X, ChestStart.Y + Delta.Y, ChestStart.Z};
        const TraceHit RunWall = Tracer.TraceHull(ChestStart, ChestEnd, 0.0f);
        if (RunWall.Fraction < 0.95f) {
            // Player would slam into a wall during the run-up; reject phantom throw.
            return std::nullopt;
        }
        ThrowOrigin.X += Delta.X;
        ThrowOrigin.Y += Delta.Y;
    }

    const Vec3 EyePos{ThrowOrigin.X, ThrowOrigin.Y, ThrowOrigin.Z + kEyeHeight};
    const Vec3 SpawnTarget{
        EyePos.X + Forward.X * 16.0f,
        EyePos.Y + Forward.Y * 16.0f,
        EyePos.Z + Forward.Z * 16.0f,
    };
    const TraceHit SpawnTrace = Tracer.TraceHull(EyePos, SpawnTarget, kHullHalfExtent);
    Vec3 Pos = SpawnTrace.EndPos;
    if (SpawnTrace.Fraction < 1.0f) {
        Pos.X += SpawnTrace.Normal.X * 0.2f;
        Pos.Y += SpawnTrace.Normal.Y * 0.2f;
        Pos.Z += SpawnTrace.Normal.Z * 0.2f;
    }

    Vec3 Vel{
        Forward.X * ThrowSpeed + PlayerVel.X * 1.25f,
        Forward.Y * ThrowSpeed + PlayerVel.Y * 1.25f,
        Forward.Z * ThrowSpeed + PlayerVel.Z,
    };

    for (int Tick = 0; Tick < kMaxTicks; ++Tick) {
        float RemainingDt = kTickDt;
        for (int Sub = 0; Sub < 4 && RemainingDt > 1e-6f; ++Sub) {
            const float HalfG = 0.5f * kGravity * RemainingDt;
            Vel.Z -= HalfG;

            const Vec3 NextPos{
                Pos.X + Vel.X * RemainingDt,
                Pos.Y + Vel.Y * RemainingDt,
                Pos.Z + Vel.Z * RemainingDt,
            };

            const TraceHit Hit = Tracer.TraceHull(Pos, NextPos, kHullHalfExtent);
            Pos = Hit.EndPos;

            if (Hit.Fraction >= 1.0f) {
                Vel.Z -= HalfG;
                break;
            }

            // Apply exact gravity over elapsed substep (RemainingDt * Hit.Fraction),
            // undoing the unused portion of the pre-trace HalfG.
            Vel.Z += HalfG - kGravity * RemainingDt * Hit.Fraction;
            Pos.X += Hit.Normal.X * 0.1f;
            Pos.Y += Hit.Normal.Y * 0.1f;
            Pos.Z += Hit.Normal.Z * 0.1f;

            // Source 2 ResolveFlyCollisionBounce: PhysicsClipVelocity(2.0) * 0.45
            const float Vn = Dot(Vel, Hit.Normal);
            if (Vn < 0.0f) {
                const float Push = Vn * kBounceNormalScale;
                Vel.X = Vel.X * kTangentialScale - Hit.Normal.X * Push;
                Vel.Y = Vel.Y * kTangentialScale - Hit.Normal.Y * Push;
                Vel.Z = Vel.Z * kTangentialScale - Hit.Normal.Z * Push;
            }

            if (Hit.Normal.Z > 0.7f && Dot(Vel, Vel) < kBloomSpeedSq) {
                if (OutFlightSeconds != nullptr) {
                    *OutFlightSeconds = static_cast<float>(Tick + 1) * kTickDt;
                }
                return Pos;
            }

            RemainingDt *= (1.0f - Hit.Fraction);
        }
    }
    return std::nullopt;
}
} // namespace

std::optional<Vec3> SimulateSmoke(const ThrowSpec& Spec, const IWorldTracer& Tracer,
                                  float* OutFlightSeconds) noexcept {
    if (const auto* Geo = dynamic_cast<const Map::MapGeometry*>(&Tracer)) {
        return SimulateSmokeImpl(Spec, *Geo, OutFlightSeconds);
    }
    return SimulateSmokeImpl(Spec, Tracer, OutFlightSeconds);
}

TrialResult RefineLineup(const TrialResult& InitialBest, Vec3 Target, const IWorldTracer& Tracer,
                         int MaxEvals, double Tolerance) noexcept {
    TrialResult Best = InitialBest;
    if (Best.TimedOut) {
        return Best;
    }

    float StepPitch = 2.0f;
    float StepYaw = 2.0f;
    int Evals = 0;

    while (Evals < MaxEvals && (StepPitch >= 0.03f || StepYaw >= 0.03f)) {
        bool Improved = false;
        const Angle Offsets[8] = {
            {StepPitch, 0.0f},     {-StepPitch, 0.0f},     {0.0f, StepYaw},
            {0.0f, -StepYaw},      {StepPitch, StepYaw},   {StepPitch, -StepYaw},
            {-StepPitch, StepYaw}, {-StepPitch, -StepYaw},
        };
        for (const auto& Off : Offsets) {
            if (Evals >= MaxEvals) {
                break;
            }
            ThrowSpec Cand = Best.Spec;
            Cand.ViewAngle.Pitch = std::clamp(Cand.ViewAngle.Pitch + Off.Pitch, -89.0f, 45.0f);
            Cand.ViewAngle.Yaw = NormalizeYaw(Cand.ViewAngle.Yaw + Off.Yaw);

            ++Evals;
            float FlightSec = 0.0f;
            const auto Landing = SimulateSmoke(Cand, Tracer, &FlightSec);
            if (!Landing.has_value()) {
                continue;
            }
            const double Loss = ComputeLoss(*Landing, Target);
            if (Loss < Best.Loss) {
                Best = TrialResult{Cand, Landing, Loss, false, FlightSec};
                Improved = true;
            }
        }
        if (!Improved) {
            StepPitch *= 0.5f;
            StepYaw *= 0.5f;
        }
    }

    // Stability-centering pass: if Best is within Tolerance but any +-0.2 deg neighbor fails,
    // nudge away from the failing direction while keeping center loss <= Tolerance.
    if (Best.Loss <= Tolerance) {
        const double StabLimit = Tolerance * 1.5;
        const Angle StabOffs[4] = {{0.2f, 0.0f}, {-0.2f, 0.0f}, {0.0f, 0.2f}, {0.0f, -0.2f}};
        auto EvalStability = [&](const ThrowSpec& Spec, int& OutPassed,
                                 Angle& OutNudgeDir) noexcept {
            OutPassed = 0;
            OutNudgeDir = Angle{0.0f, 0.0f};
            for (const auto& Off : StabOffs) {
                ThrowSpec P = Spec;
                P.ViewAngle.Pitch = std::clamp(P.ViewAngle.Pitch + Off.Pitch, -89.0f, 45.0f);
                P.ViewAngle.Yaw = NormalizeYaw(P.ViewAngle.Yaw + Off.Yaw);
                const auto L = SimulateSmoke(P, Tracer);
                if (L.has_value() && ComputeLoss(*L, Target) <= StabLimit) {
                    ++OutPassed;
                } else {
                    OutNudgeDir.Pitch -= Off.Pitch;
                    OutNudgeDir.Yaw -= Off.Yaw;
                }
            }
        };

        int BestPassed = 0;
        Angle NudgeDir{};
        EvalStability(Best.Spec, BestPassed, NudgeDir);
        if (BestPassed < 4 && (NudgeDir.Pitch != 0.0f || NudgeDir.Yaw != 0.0f)) {
            for (const float Scale : {1.25f, 2.0f, 3.0f}) {
                ThrowSpec Cand = Best.Spec;
                Cand.ViewAngle.Pitch =
                    std::clamp(Cand.ViewAngle.Pitch + NudgeDir.Pitch * Scale, -89.0f, 45.0f);
                Cand.ViewAngle.Yaw = NormalizeYaw(Cand.ViewAngle.Yaw + NudgeDir.Yaw * Scale);
                float CandFlight = 0.0f;
                const auto Landing = SimulateSmoke(Cand, Tracer, &CandFlight);
                if (!Landing.has_value()) {
                    continue;
                }
                const double Loss = ComputeLoss(*Landing, Target);
                if (Loss > Tolerance) {
                    continue;
                }
                int CandPassed = 0;
                Angle UnusedDir{};
                EvalStability(Cand, CandPassed, UnusedDir);
                if (CandPassed > BestPassed) {
                    Best = TrialResult{Cand, Landing, Loss, false, CandFlight};
                    BestPassed = CandPassed;
                    if (BestPassed == 4) {
                        break;
                    }
                }
            }
        }
    }

    return Best;
}

} // namespace Smokes::Optimizer
