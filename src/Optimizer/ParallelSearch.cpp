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

[[nodiscard]] std::vector<ThrowMode> BuildOrderedModes(Vec3 Origin, Vec3 Target, bool StaticOnly) {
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
    if (EffDist > 1650.0f || !StaticOnly) {
        Modes.push_back({ButtonMode::Lmb, MoveMode::WJump});
    }
    if (!StaticOnly) {
        Modes.push_back({ButtonMode::Lmb, MoveMode::Run});
        Modes.push_back({ButtonMode::Lmb, MoveMode::RunJump});
    }
    return Modes;
}

struct RankedCandidate {
    TrialResult Result{};
    int Stable4 = 0;  // 0..4 pass at +-0.2 deg
    int Margin05 = 0; // 0..4 pass at +-0.5 deg
    int Margin10 = 0; // 0..4 pass at +-1.0 deg
    bool InTol = false;
    bool TightHit = false; // Loss <= Tolerance * 0.6
};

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
        const bool AWide = (A.Margin05 >= 3);
        const bool BWide = (B.Margin05 >= 3);
        if (AWide != BWide) {
            return AWide;
        }
        if (A.TightHit != B.TightHit) {
            return A.TightHit;
        }
        const int ARank = MoveSimplicityRank(A.Result.Spec.Mode.Move);
        const int BRank = MoveSimplicityRank(B.Result.Spec.Mode.Move);
        if (ARank != BRank) {
            return ARank < BRank;
        }
        const int AFlight = FlightTier(A.Result.FlightSeconds);
        const int BFlight = FlightTier(B.Result.FlightSeconds);
        if (AFlight != BFlight) {
            return AFlight < BFlight;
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

void SearchSpotThreeStage(Vec3 Spot, Vec3 Target, const IWorldTracer& Tracer,
                          const ParallelSearchConfig& Config, const std::atomic<bool>& CancelFlag,
                          std::vector<RankedCandidate>& OutBest, int& OutEvals) {
    const float BaseYaw =
        NormalizeYaw(std::atan2(Target.Y - Spot.Y, Target.X - Spot.X) * kRadToDeg);
    const auto Modes = BuildOrderedModes(Spot, Target, Config.StaticOnly);
    const float GridStep = (Config.BudgetPerSpot >= 300) ? 2.0f : 3.0f;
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

            // Stage 1: Dense coarse sweep over pitch x yaw (zero blind spots >= GridStep).
            for (int Pi = 0; Pi < PitchSteps; ++Pi) {
                if (CancelFlag.load(std::memory_order_acquire)) {
                    return;
                }
                const float Pitch =
                    std::min(kPitchMax, kPitchMin + static_cast<float>(Pi) * GridStep);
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
    constexpr float kClearRad = 20.0f; // CS2 player hull is +-16u; +4u safety margin
    constexpr float kDiag = kClearRad * 0.70710678f;
    static constexpr float kDirs[8][2] = {
        {kClearRad, 0.0f},  {-kClearRad, 0.0f}, {0.0f, kClearRad},  {0.0f, -kClearRad},
        {kDiag, kDiag},     {kDiag, -kDiag},    {-kDiag, kDiag},    {-kDiag, -kDiag},
    };
    for (const float ZOff : {18.0f, 54.0f}) {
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
            // 2. Must have walkable floor underneath.
            const Vec3 FloorProbeEnd{CandChest.X, CandChest.Y, Center.Z - 72.0f};
            const auto FloorHit = Tracer.TraceHull(CandChest, FloorProbeEnd, 0.0f);
            if (FloorHit.Fraction >= 1.0f || FloorHit.Normal.Z <= 0.7f) {
                continue;
            }
            // 3. Must have full 360-deg +-20u player hull & 74u head clearance.
            const Vec3 CandFeet{FloorHit.EndPos.X, FloorHit.EndPos.Y, FloorHit.EndPos.Z + 1.0f};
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

    auto WorkerFn = [&]() {
        while (!CancelFlag.load(std::memory_order_acquire)) {
            if (CleanHitsFound.load(std::memory_order_acquire) >= 2) {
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
            if (Top.InTol && Top.Stable4 == 4 && Top.Margin05 >= 3 && Top.TightHit &&
                MoveSimplicityRank(Top.Result.Spec.Mode.Move) <= 1 &&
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

    const std::size_t Keep = std::min<std::size_t>(
        AllRanked.size(), static_cast<std::size_t>(std::max(1, Config.MaxCandidates)));
    Result.TopCandidates.reserve(Keep);
    for (std::size_t I = 0; I < Keep; ++I) {
        Result.TopCandidates.push_back(AllRanked[I].Result);
    }
    Result.TotalTrials = TotalTrials.load(std::memory_order_acquire);
    Result.SpotsSearched = SpotsDone.load(std::memory_order_acquire);
    return Result;
}

} // namespace Smokes::Optimizer
