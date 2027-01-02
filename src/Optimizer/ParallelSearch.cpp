#include "Optimizer/ParallelSearch.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <thread>

namespace Smokes::Optimizer {

namespace {
constexpr float kPitchMin = -85.0f;
constexpr float kPitchMax = 8.0f;
constexpr float kRadToDeg = 57.295779513082320876f;
constexpr float kDegToRad = 0.01745329251994329577f;

[[nodiscard]] double HaltonSeq(int Index, int Base) noexcept {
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

[[nodiscard]] bool HasAimLandmark(Vec3 FeetOrigin, Angle Aim,
                                  const IWorldTracer& Tracer) noexcept {
    constexpr int kN = 9;
    constexpr int kHalf = kN / 2;
    constexpr float kMaxDist = 4096.0f;
    constexpr float kDirectMax = 2500.0f;
    constexpr float kDepthJump = 128.0f;
    constexpr float kNormalDot = 0.85f;

    struct RayCell {
        bool Hit = false;
        float Dist = 4096.0f;
        Vec3 Normal{};
    };
    RayCell Grid[kN * kN];
    const Vec3 Eye{FeetOrigin.X, FeetOrigin.Y, FeetOrigin.Z + 64.0f};

    for (int Row = 0; Row < kN; ++Row) {
        const float DP = static_cast<float>(Row - kHalf);
        for (int Col = 0; Col < kN; ++Col) {
            const float DY = static_cast<float>(Col - kHalf);
            const float PRad = std::clamp(Aim.Pitch + DP, -89.0f, 89.0f) * kDegToRad;
            const float YRad = NormalizeYaw(Aim.Yaw + DY) * kDegToRad;
            const float CosP = std::cos(PRad);
            const Vec3 End{
                Eye.X + CosP * std::cos(YRad) * kMaxDist,
                Eye.Y + CosP * std::sin(YRad) * kMaxDist,
                Eye.Z - std::sin(PRad) * kMaxDist,
            };
            const auto Hit = Tracer.TraceHull(Eye, End, 0.0f);
            auto& C = Grid[Row * kN + Col];
            C.Hit = (Hit.Fraction < 0.999f);
            C.Dist = C.Hit ? (Hit.Fraction * kMaxDist) : kMaxDist;
            C.Normal = Hit.Normal;
        }
    }

    const auto& Center = Grid[kHalf * kN + kHalf];
    if (Center.Hit && Center.Dist <= kDirectMax) {
        return true;
    }

    const auto IsEdge = [](const RayCell& A, const RayCell& B) noexcept {
        if (A.Hit != B.Hit) {
            return true;
        }
        if (!A.Hit) {
            return false;
        }
        if (std::fabs(A.Dist - B.Dist) > kDepthJump) {
            return true;
        }
        const float Dot =
            A.Normal.X * B.Normal.X + A.Normal.Y * B.Normal.Y + A.Normal.Z * B.Normal.Z;
        return Dot < kNormalDot;
    };

    for (int Row = 0; Row < kN; ++Row) {
        const float DP = static_cast<float>(Row - kHalf);
        for (int Col = 0; Col < kN; ++Col) {
            const float DY = static_cast<float>(Col - kHalf);
            if (DP * DP + DY * DY > 6.25f) {
                continue; // Match AimLandmarkCheck <= 2.5 deg pass threshold
            }
            const auto& C = Grid[Row * kN + Col];
            if ((Col + 1 < kN && IsEdge(C, Grid[Row * kN + Col + 1])) ||
                (Row + 1 < kN && IsEdge(C, Grid[(Row + 1) * kN + Col]))) {
                return true;
            }
        }
    }
    return false;
}

[[nodiscard]] int ComputeRobustHits16(const ThrowSpec& Spec, Vec3 Target,
                                      const IWorldTracer& Tracer, double Tolerance,
                                      int& OutEvals) noexcept {
    int Hits = 0;
    for (int I = 1; I <= 16; ++I) {
        const float DPitch = static_cast<float>((HaltonSeq(I, 2) * 2.0 - 1.0) * 0.5);
        const float DYaw = static_cast<float>((HaltonSeq(I, 3) * 2.0 - 1.0) * 0.5);
        const float DX = static_cast<float>((HaltonSeq(I, 5) * 2.0 - 1.0) * 4.0);
        const float DY = static_cast<float>((HaltonSeq(I, 7) * 2.0 - 1.0) * 4.0);

        ThrowSpec P = Spec;
        P.Origin.X += DX;
        P.Origin.Y += DY;
        P.ViewAngle.Pitch = std::clamp(P.ViewAngle.Pitch + DPitch, kPitchMin, kPitchMax);
        P.ViewAngle.Yaw = NormalizeYaw(P.ViewAngle.Yaw + DYaw);
        ++OutEvals;
        if (const auto Land = SimulateSmoke(P, Tracer);
            Land.has_value() && ComputeLoss(*Land, Target) <= Tolerance) {
            ++Hits;
        }
    }
    return Hits;
}

[[nodiscard]] int MoveSimplicityRank(MoveMode Move) noexcept {
    switch (Move) {
    case MoveMode::Stand:
        return 0;
    case MoveMode::Jump:
        return 1;
    case MoveMode::WJump:
        return 2;
    case MoveMode::Run:
        return 3;
    case MoveMode::RunJump:
        return 4;
    }
    return 5;
}

[[nodiscard]] bool ModeUsesRunTicks(MoveMode Move) noexcept {
    return Move == MoveMode::Run || Move == MoveMode::RunJump;
}

[[nodiscard]] std::vector<ThrowMode> BuildOrderedModes(Vec3 Origin, Vec3 Target,
                                                       bool /*StaticOnly*/) {
    const float HorizDist = std::hypot(Target.X - Origin.X, Target.Y - Origin.Y);
    const float DropBonus = std::max(0.0f, Origin.Z - Target.Z) * 1.5f;
    const float EffDist = std::max(0.0f, HorizDist - DropBonus);

    std::vector<ThrowMode> Modes;
    Modes.reserve(12);

    if (EffDist <= 2150.0f) {
        Modes.push_back({ButtonMode::Lmb, MoveMode::Stand});
    }
    if (EffDist <= 1650.0f) {
        Modes.push_back({ButtonMode::LmbRmb, MoveMode::Stand});
    }
    if (EffDist <= 1050.0f) {
        Modes.push_back({ButtonMode::Rmb, MoveMode::Stand});
    }
    Modes.push_back({ButtonMode::Lmb, MoveMode::Jump});
    if (EffDist <= 1650.0f) {
        Modes.push_back({ButtonMode::LmbRmb, MoveMode::Jump});
    }
    if (EffDist <= 1050.0f) {
        Modes.push_back({ButtonMode::Rmb, MoveMode::Jump});
    }
    return Modes;
}

struct RankedCandidate {
    TrialResult Result{};
    int Stable4 = 0;    // 0..4 pass at +-0.2 deg
    int Margin05 = 0;   // 0..4 pass at +-0.5 deg
    int Margin10 = 0;   // 0..4 pass at +-1.0 deg
    int RobustHits = 0; // 0..16 pass under +-0.5 deg aim & +-4u XY QMC
    bool InTol = false;
    bool TightHit = false;    // Loss <= Tolerance * 0.6
    bool HasLandmark = false; // Visual aim landmark within +-4 deg cone
};

[[nodiscard]] int RobustTier(int RobustHits) noexcept {
    if (RobustHits >= 12) {
        return 2; // >= 75.0% P(hit)
    }
    if (RobustHits >= 9) {
        return 1; // >= 56.25% P(hit)
    }
    return 0;
}

[[nodiscard]] int FlightTier(float FlightSeconds) noexcept {
    if (FlightSeconds <= 4.5f) {
        return 0; // Fast practical execute
    }
    if (FlightSeconds <= 6.0f) {
        return 1; // Medium high-arc
    }
    return 2; // Slow mortar / moon-shot
}

[[nodiscard]] bool IsBetterCandidate(const RankedCandidate& A, const RankedCandidate& B) noexcept {
    if (A.InTol != B.InTol) {
        return A.InTol;
    }
    if (A.InTol) {
        const bool AStab = (A.Stable4 == 4);
        const bool BStab = (B.Stable4 == 4);
        if (AStab != BStab) {
            return AStab;
        }
        if (A.Stable4 != B.Stable4) {
            return A.Stable4 > B.Stable4;
        }
        if (A.HasLandmark != B.HasLandmark) {
            return A.HasLandmark;
        }
        const int ARob = RobustTier(A.RobustHits);
        const int BRob = RobustTier(B.RobustHits);
        if (ARob != BRob) {
            return ARob > BRob;
        }
        const int ARank = MoveSimplicityRank(A.Result.Spec.Mode.Move);
        const int BRank = MoveSimplicityRank(B.Result.Spec.Mode.Move);
        if (ARank != BRank) {
            return ARank < BRank;
        }
        if (A.TightHit != B.TightHit) {
            return A.TightHit;
        }
        const int AFlight = FlightTier(A.Result.FlightSeconds);
        const int BFlight = FlightTier(B.Result.FlightSeconds);
        if (AFlight != BFlight) {
            return AFlight < BFlight;
        }
        if (A.RobustHits != B.RobustHits) {
            return A.RobustHits > B.RobustHits;
        }
        if (A.Margin05 != B.Margin05) {
            return A.Margin05 > B.Margin05;
        }
        if (A.Margin10 != B.Margin10) {
            return A.Margin10 > B.Margin10;
        }
    }
    return A.Result.Loss < B.Result.Loss;
}

[[nodiscard]] RankedCandidate EvaluateMarginAndCenter(const TrialResult& Initial, Vec3 Target,
                                                      const IWorldTracer& Tracer, double Tolerance,
                                                      int& OutEvals) noexcept {
    // RefineLineup already performs 8-way zoom + +-0.2 deg stability-centering nudge.
    TrialResult Best = RefineLineup(Initial, Target, Tracer, 40, Tolerance);
    OutEvals += 40;

    RankedCandidate Rc{};
    Rc.Result = Best;
    Rc.InTol = (!Best.TimedOut && Best.Loss <= Tolerance);
    Rc.TightHit = (!Best.TimedOut && Best.Loss <= Tolerance * 0.6);
    if (!Rc.InTol) {
        return Rc;
    }

    const double StabLimit = Tolerance * 1.5;
    const Angle Offs[4] = {{0.2f, 0.0f}, {-0.2f, 0.0f}, {0.0f, 0.2f}, {0.0f, -0.2f}};
    for (const auto& Off : Offs) {
        ThrowSpec P = Best.Spec;
        P.ViewAngle.Pitch = std::clamp(P.ViewAngle.Pitch + Off.Pitch, kPitchMin, kPitchMax);
        P.ViewAngle.Yaw = NormalizeYaw(P.ViewAngle.Yaw + Off.Yaw);
        ++OutEvals;
        if (const auto L = SimulateSmoke(P, Tracer);
            L.has_value() && ComputeLoss(*L, Target) <= StabLimit) {
            ++Rc.Stable4;
        }
    }

    // Probe wider safe-window rings (+-0.5 deg, +-1.0 deg) to rank wider windows first.
    if (Rc.Stable4 == 4) {
        const auto ProbeRing = [&](float Deg) {
            int Pass = 0;
            const Angle Ring[4] = {{Deg, 0.0f}, {-Deg, 0.0f}, {0.0f, Deg}, {0.0f, -Deg}};
            for (const auto& Off : Ring) {
                ThrowSpec P = Best.Spec;
                P.ViewAngle.Pitch = std::clamp(P.ViewAngle.Pitch + Off.Pitch, kPitchMin, kPitchMax);
                P.ViewAngle.Yaw = NormalizeYaw(P.ViewAngle.Yaw + Off.Yaw);
                ++OutEvals;
                if (const auto L = SimulateSmoke(P, Tracer);
                    L.has_value() && ComputeLoss(*L, Target) <= StabLimit) {
                    ++Pass;
                }
            }
            return Pass;
        };
        Rc.Margin05 = ProbeRing(0.5f);
        Rc.Margin10 = ProbeRing(1.0f);
        Rc.RobustHits = ComputeRobustHits16(Best.Spec, Target, Tracer, Tolerance, OutEvals);
        Rc.HasLandmark = HasAimLandmark(Best.Spec.Origin, Best.Spec.ViewAngle, Tracer);
    }
    return Rc;
}

[[nodiscard]] TrialResult ZoomBasin(const TrialResult& Seed, Vec3 Target,
                                    const IWorldTracer& Tracer, int& OutEvals) noexcept {
    TrialResult Best = Seed;
    for (const float Step : {1.2f, 0.4f, 0.12f, 0.03f}) {
        const Angle Offsets[8] = {
            {Step, 0.0f}, {-Step, 0.0f}, {0.0f, Step},  {0.0f, -Step},
            {Step, Step}, {Step, -Step}, {-Step, Step}, {-Step, -Step},
        };
        for (const auto& Off : Offsets) {
            ThrowSpec Cand = Best.Spec;
            Cand.ViewAngle.Pitch =
                std::clamp(Cand.ViewAngle.Pitch + Off.Pitch, kPitchMin, kPitchMax);
            Cand.ViewAngle.Yaw = NormalizeYaw(Cand.ViewAngle.Yaw + Off.Yaw);
            ++OutEvals;
            float FlightSec = 0.0f;
            if (const auto Land = SimulateSmoke(Cand, Tracer, &FlightSec); Land.has_value()) {
                const double Loss = ComputeLoss(*Land, Target);
                if (Loss < Best.Loss) {
                    Best = TrialResult{Cand, Land, Loss, false, FlightSec};
                }
            }
        }
    }
    return Best;
}

[[nodiscard]] bool CanReachTargetBallistically(Vec3 Spot, Vec3 Target, ThrowMode Mode,
                                               int RunTicks, float PitchDeg) noexcept {
    constexpr float kGravity = 320.0f;
    constexpr float kThrowSpeed = 675.0f;
    constexpr float kJumpVelZ = 301.993377f;
    constexpr float kTickDt = 1.0f / 64.0f;

    float Ratio = 1.0f;
    if (Mode.Button == ButtonMode::LmbRmb) {
        Ratio = 0.5f;
    } else if (Mode.Button == ButtonMode::Rmb) {
        Ratio = 0.0f;
    }
    const float ThrowSpeed = kThrowSpeed * (0.3f + 0.7f * Ratio);
    float AdjPitch = PitchDeg - (90.0f - std::abs(PitchDeg)) * (10.0f / 90.0f);
    const float PitchRad = AdjPitch * kDegToRad;

    float Vxy = std::cos(PitchRad) * ThrowSpeed;
    float Vz = -std::sin(PitchRad) * ThrowSpeed;
    float RunDisp = 0.0f;

    if (Mode.Move == MoveMode::Jump || Mode.Move == MoveMode::WJump ||
        Mode.Move == MoveMode::RunJump) {
        Vz += kJumpVelZ;
    }
    if (Mode.Move == MoveMode::WJump) {
        Vxy += 245.0f * 1.25f;
    } else if (Mode.Move == MoveMode::Run || Mode.Move == MoveMode::RunJump) {
        const float Ramp = std::clamp(static_cast<float>(RunTicks) / 16.0f, 0.25f, 1.0f);
        const float RunSpeed = 245.0f * Ramp;
        Vxy += RunSpeed * 1.25f;
        RunDisp = RunSpeed * (static_cast<float>(RunTicks) * kTickDt) * 0.7f;
    }

    const float StartZ = Spot.Z + 64.0f - std::sin(PitchRad) * 16.0f;
    // Allow dipping up to 256u below Target.Z (e.g. bouncing off Mid floor up onto Xbox) and
    // 1.30x geometric bounce-series horizontal travel (sum_{k>=0} 0.45^(2k) ~= 1.254).
    const float DropZ = StartZ - (Target.Z - 256.0f);
    const float Disc = Vz * Vz + 2.0f * kGravity * DropZ;
    if (Disc < 0.0f) {
        return false;
    }
    const float FlightSec = std::min(10.0f, (Vz + std::sqrt(Disc)) / kGravity);
    const float MaxRangeXY = std::max(0.0f, Vxy) * FlightSec * 1.30f + RunDisp + 120.0f;
    const float DistXY = std::hypot(Target.X - Spot.X, Target.Y - Spot.Y);
    return DistXY <= MaxRangeXY;
}

void SearchSpotThreeStage(Vec3 Spot, Vec3 Target, const IWorldTracer& Tracer,
                          const ParallelSearchConfig& Config, const std::atomic<bool>& CancelFlag,
                          std::vector<RankedCandidate>& OutBest, int& OutEvals) {
    const float BaseYaw =
        NormalizeYaw(std::atan2(Target.Y - Spot.Y, Target.X - Spot.X) * kRadToDeg);
    const auto Modes = BuildOrderedModes(Spot, Target, Config.StaticOnly);
    const float GridStep = (Config.BudgetPerSpot >= 1200)  ? 1.25f
                           : (Config.BudgetPerSpot >= 750) ? 1.5f
                           : (Config.BudgetPerSpot >= 300) ? 2.0f
                                                           : 3.0f;
    const int PitchSteps =
        std::max(2, static_cast<int>(std::floor((kPitchMax - kPitchMin) / GridStep)) + 1);
    const int YawSteps =
        std::max(2, static_cast<int>(std::floor((2.0f * Config.YawMarginDeg) / GridStep)) + 1);

    std::vector<TrialResult> Grid;
    Grid.resize(static_cast<std::size_t>(PitchSteps * YawSteps));

    bool FoundCleanStatic = false;
    for (const auto& Mode : Modes) {
        if (CancelFlag.load(std::memory_order_acquire)) {
            return;
        }
        // Once we already have a clean 4/4 stable Stand or Jump hit at this spot, skip harder
        // modes.
        if (FoundCleanStatic && MoveSimplicityRank(Mode.Move) >= 2) {
            break;
        }

        const int RunChoices[2] = {16, 40};
        const int NumRuns = ModeUsesRunTicks(Mode.Move) ? 2 : 1;

        for (int RIdx = 0; RIdx < NumRuns; ++RIdx) {
            const int RunTicks = ModeUsesRunTicks(Mode.Move) ? RunChoices[RIdx] : 0;

            // Stage 1: Dense coarse sweep over pitch x yaw (zero blind spots >= GridStep),
            // pruned analytically when a (Mode, RunTicks, Pitch) cannot reach Target ballistically.
            for (int Pi = 0; Pi < PitchSteps; ++Pi) {
                if (CancelFlag.load(std::memory_order_acquire)) {
                    return;
                }
                const float Pitch =
                    std::min(kPitchMax, kPitchMin + static_cast<float>(Pi) * GridStep);
                if (!CanReachTargetBallistically(Spot, Target, Mode, RunTicks, Pitch)) {
                    for (int Yi = 0; Yi < YawSteps; ++Yi) {
                        const float DYaw = -Config.YawMarginDeg + static_cast<float>(Yi) * GridStep;
                        const float Yaw = NormalizeYaw(BaseYaw + DYaw);
                        ThrowSpec Spec{Spot, Angle{Pitch, Yaw}, Mode, RunTicks};
                        Grid[static_cast<std::size_t>(Pi * YawSteps + Yi)] =
                            TrialResult{Spec, std::nullopt, kTimeoutLoss, true, 0.0f};
                    }
                    continue;
                }
                for (int Yi = 0; Yi < YawSteps; ++Yi) {
                    const float DYaw = -Config.YawMarginDeg + static_cast<float>(Yi) * GridStep;
                    const float Yaw = NormalizeYaw(BaseYaw + DYaw);
                    ThrowSpec Spec{Spot, Angle{Pitch, Yaw}, Mode, RunTicks};
                    float FlightSec = 0.0f;
                    ++OutEvals;
                    const auto Land = SimulateSmoke(Spec, Tracer, &FlightSec);
                    const bool TimedOut = !Land.has_value();
                    const double Loss = TimedOut ? kTimeoutLoss : ComputeLoss(*Land, Target);
                    Grid[static_cast<std::size_t>(Pi * YawSteps + Yi)] =
                        TrialResult{Spec, Land, Loss, TimedOut, FlightSec};
                }
            }

            // Collect 2D local minima (plus global best) separated by >= 4 deg.
            std::vector<TrialResult> Minima;
            Minima.reserve(32);
            for (int Pi = 0; Pi < PitchSteps; ++Pi) {
                for (int Yi = 0; Yi < YawSteps; ++Yi) {
                    const auto& Cell = Grid[static_cast<std::size_t>(Pi * YawSteps + Yi)];
                    if (Cell.TimedOut) {
                        continue;
                    }
                    bool IsMin = true;
                    for (int Dp = -1; Dp <= 1 && IsMin; ++Dp) {
                        for (int Dy = -1; Dy <= 1; ++Dy) {
                            if (Dp == 0 && Dy == 0) {
                                continue;
                            }
                            const int Np = Pi + Dp;
                            const int Ny = Yi + Dy;
                            if (Np >= 0 && Np < PitchSteps && Ny >= 0 && Ny < YawSteps) {
                                if (Grid[static_cast<std::size_t>(Np * YawSteps + Ny)].Loss <
                                    Cell.Loss) {
                                    IsMin = false;
                                    break;
                                }
                            }
                        }
                    }
                    if (IsMin) {
                        Minima.push_back(Cell);
                    }
                }
            }

            std::sort(Minima.begin(), Minima.end(),
                      [](const TrialResult& A, const TrialResult& B) { return A.Loss < B.Loss; });

            std::vector<TrialResult> Basins;
            Basins.reserve(8);
            for (const auto& M : Minima) {
                if (Basins.size() >= 8) {
                    break;
                }
                if (!Basins.empty() && M.Loss > 600.0 && Basins.size() >= 3) {
                    break;
                }
                bool TooClose = false;
                for (const auto& B : Basins) {
                    const float Dp = std::fabs(M.Spec.ViewAngle.Pitch - B.Spec.ViewAngle.Pitch);
                    const float Dy =
                        std::fabs(NormalizeYaw(M.Spec.ViewAngle.Yaw - B.Spec.ViewAngle.Yaw));
                    if (Dp < 4.0f && Dy < 4.0f) {
                        TooClose = true;
                        break;
                    }
                }
                if (!TooClose) {
                    Basins.push_back(M);
                }
            }

            // Stage 2 & 3: Zoom each distinct basin to <1u and score stability + safe margin.
            for (const auto& Seed : Basins) {
                if (CancelFlag.load(std::memory_order_acquire)) {
                    return;
                }
                const TrialResult Zoomed = ZoomBasin(Seed, Target, Tracer, OutEvals);
                const RankedCandidate Rc =
                    EvaluateMarginAndCenter(Zoomed, Target, Tracer, Config.Tolerance, OutEvals);
                OutBest.push_back(Rc);
                if (Rc.InTol && Rc.Stable4 == 4 && MoveSimplicityRank(Mode.Move) <= 1) {
                    FoundCleanStatic = true;
                }
            }
        }
    }
}
} // namespace

[[nodiscard]] bool HasPlayerHullClearance(Vec3 FeetPos, const IWorldTracer& Tracer) noexcept {
    // CS2 player hull is an AABB of +-16u XY (corner radius 22.63u) x 72u Z.
    // Check +-19u XY (both cardinals and full +-19u AABB corners, not a 20u circle whose
    // diagonals at +-14.1u fall inside the player's +-16u box corners!) across 4 heights.
    constexpr float kClear = 19.0f;
    static constexpr float kDirs[8][2] = {
        {kClear, 0.0f},  {-kClear, 0.0f}, {0.0f, kClear},  {0.0f, -kClear},
        {kClear, kClear}, {kClear, -kClear}, {-kClear, kClear}, {-kClear, -kClear},
    };
    for (const float ZOff : {10.0f, 28.0f, 48.0f, 66.0f}) {
        const Vec3 C{FeetPos.X, FeetPos.Y, FeetPos.Z + ZOff};
        for (const auto& D : kDirs) {
            const Vec3 E{C.X + D[0], C.Y + D[1], C.Z};
            if (Tracer.TraceHull(C, E, 0.0f).Fraction < 0.99f) {
                return false;
            }
        }
    }
    const Vec3 HeadStart{FeetPos.X, FeetPos.Y, FeetPos.Z + 12.0f};
    const Vec3 HeadEnd{FeetPos.X, FeetPos.Y, FeetPos.Z + 74.0f};
    return Tracer.TraceHull(HeadStart, HeadEnd, 0.0f).Fraction >= 0.99f;
}

std::vector<Vec3> SampleWalkableOrigins(Vec3 Center, const IWorldTracer& Tracer, float Radius) {
    std::vector<Vec3> Spots;
    const std::size_t MaxSpots = (Radius > 140.0f) ? 17u : 9u;
    Spots.reserve(MaxSpots);
    if (HasPlayerHullClearance(Center, Tracer) || Radius <= 1.0f) {
        Spots.push_back(Center);
    }

    if (Radius <= 1.0f) {
        return Spots;
    }

    constexpr float kTwoPi = 6.28318530717958647692f;
    const float Rings[3] = {Radius * 0.38f, Radius * 0.70f, Radius};
    const int Counts[3] = {4, 8, 8};

    const Vec3 CenterChest{Center.X, Center.Y, Center.Z + 48.0f};
    for (int RingIdx = 0; RingIdx < 3 && Spots.size() < MaxSpots; ++RingIdx) {
        if (Radius <= 140.0f && RingIdx == 0) {
            continue; // 2 rings are plenty for smaller zones.
        }
        const float R = Rings[RingIdx];
        const int Count = Counts[RingIdx];
        const float Phase = (RingIdx == 1) ? (kTwoPi / 16.0f) : 0.0f;
        for (int I = 0; I < Count && Spots.size() < MaxSpots; ++I) {
            const float AngleRad =
                Phase + (kTwoPi * static_cast<float>(I)) / static_cast<float>(Count);
            const float Ox = std::cos(AngleRad) * R;
            const float Oy = std::sin(AngleRad) * R;

            const Vec3 CandChest{Center.X + Ox, Center.Y + Oy, Center.Z + 48.0f};
            // 1. Horizontal path must not pass through a wall (0u ray so a wall-adjacent Center
            // doesn't reject every ring spot; full +-18u player hull is checked at Cand below).
            if (const auto WallHit = Tracer.TraceHull(CenterChest, CandChest, 0.0f);
                WallHit.Fraction < 0.99f) {
                continue;
            }
            // 2. Must have walkable floor underneath. Trace with the player's +-16u hull radius
            // so sloped stairs/ramps place CandFeet.Z above the highest uphill step under the
            // player's footprint rather than sinking the uphill hull corner into the stairs.
            const Vec3 FloorProbeEnd{CandChest.X, CandChest.Y, Center.Z - 72.0f};
            const auto FloorHit = Tracer.TraceHull(CandChest, FloorProbeEnd, 16.0f);
            if (FloorHit.Fraction >= 1.0f || FloorHit.Normal.Z <= 0.7f) {
                continue;
            }
            // 3. Must have full 360-deg +-20u player hull & 74u head clearance.
            const Vec3 CandFeet{FloorHit.EndPos.X, FloorHit.EndPos.Y,
                                FloorHit.EndPos.Z - 16.0f + 1.0f};
            if (!HasPlayerHullClearance(CandFeet, Tracer)) {
                continue;
            }
            Spots.push_back(CandFeet);
        }
    }

    if (Spots.empty()) {
        Spots.push_back(Center);
    }
    return Spots;
}

ParallelSearchResult RunParallelSearch(Vec3 Origin, Vec3 Target, const IWorldTracer& Tracer,
                                       const ParallelSearchConfig& Config,
                                       const std::atomic<bool>& CancelFlag) {
    ParallelSearchResult Result{};
    const auto Spots = SampleWalkableOrigins(Origin, Tracer, Config.SpotRadius);
    if (Spots.empty()) {
        return Result;
    }

    const unsigned int HwThreads = std::max(1u, std::thread::hardware_concurrency());
    const unsigned int Requested =
        (Config.WorkerCount > 0) ? static_cast<unsigned int>(Config.WorkerCount) : HwThreads;
    const std::size_t NumWorkers =
        std::min<std::size_t>(std::max<unsigned int>(1u, Requested), Spots.size());

    std::atomic<std::size_t> NextSpot{0};
    std::atomic<int> TotalTrials{0};
    std::atomic<int> SpotsDone{0};
    std::atomic<int> CleanHitsFound{0};
    std::mutex ResultsMutex;
    std::vector<RankedCandidate> AllRanked;

    const int EarlyStopCleanHits = (Config.BudgetPerSpot >= 750) ? 4 : 2;
    auto WorkerFn = [&]() {
        while (!CancelFlag.load(std::memory_order_acquire)) {
            if (CleanHitsFound.load(std::memory_order_acquire) >= EarlyStopCleanHits) {
                break;
            }
            const std::size_t Idx = NextSpot.fetch_add(1, std::memory_order_acq_rel);
            if (Idx >= Spots.size()) {
                break;
            }

            std::vector<RankedCandidate> SpotCands;
            int SpotEvals = 0;
            SearchSpotThreeStage(Spots[Idx], Target, Tracer, Config, CancelFlag, SpotCands,
                                 SpotEvals);

            TotalTrials.fetch_add(SpotEvals, std::memory_order_acq_rel);
            SpotsDone.fetch_add(1, std::memory_order_acq_rel);

            if (CancelFlag.load(std::memory_order_acquire) || SpotCands.empty()) {
                continue;
            }

            std::sort(SpotCands.begin(), SpotCands.end(), IsBetterCandidate);
            const auto& Top = SpotCands.front();
            if (Top.InTol && Top.Stable4 == 4 && Top.HasLandmark && Top.RobustHits >= 13 &&
                Top.TightHit && MoveSimplicityRank(Top.Result.Spec.Mode.Move) == 0 &&
                FlightTier(Top.Result.FlightSeconds) == 0) {
                CleanHitsFound.fetch_add(1, std::memory_order_acq_rel);
            }

            std::scoped_lock Lock(ResultsMutex);
            const std::size_t KeepSpot = std::min<std::size_t>(SpotCands.size(), 2u);
            for (std::size_t K = 0; K < KeepSpot; ++K) {
                AllRanked.push_back(SpotCands[K]);
            }
        }
    };

    std::vector<std::thread> Threads;
    Threads.reserve(NumWorkers);
    for (std::size_t W = 0; W < NumWorkers; ++W) {
        Threads.emplace_back(WorkerFn);
    }
    for (auto& T : Threads) {
        if (T.joinable()) {
            T.join();
        }
    }

    std::sort(AllRanked.begin(), AllRanked.end(), IsBetterCandidate);

    const std::size_t Keep = static_cast<std::size_t>(std::max(1, Config.MaxCandidates));
    Result.TopCandidates.reserve(Keep);
    for (const auto& Cand : AllRanked) {
        if (Result.TopCandidates.size() >= Keep) {
            break;
        }
        bool Duplicate = false;
        for (const auto& Kept : Result.TopCandidates) {
            if (Kept.Spec.Mode.Button == Cand.Result.Spec.Mode.Button &&
                Kept.Spec.Mode.Move == Cand.Result.Spec.Mode.Move) {
                const float Ox = Kept.Spec.Origin.X - Cand.Result.Spec.Origin.X;
                const float Oy = Kept.Spec.Origin.Y - Cand.Result.Spec.Origin.Y;
                const float Dyaw = std::fabs(Kept.Spec.ViewAngle.Yaw - Cand.Result.Spec.ViewAngle.Yaw);
                const float Dpitch =
                    std::fabs(Kept.Spec.ViewAngle.Pitch - Cand.Result.Spec.ViewAngle.Pitch);
                if (Ox * Ox + Oy * Oy < 24.0f * 24.0f && Dyaw < 3.0f && Dpitch < 3.0f) {
                    Duplicate = true;
                    break;
                }
            }
        }
        if (!Duplicate) {
            Result.TopCandidates.push_back(Cand.Result);
        }
    }
    Result.TotalTrials = TotalTrials.load(std::memory_order_acquire);
    Result.SpotsSearched = SpotsDone.load(std::memory_order_acquire);
    return Result;
}

} // namespace Smokes::Optimizer
