#include "Optimizer/ParallelSearch.hpp"

#include "Optimizer/SmokeOptimizer.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <thread>

namespace Smokes::Optimizer {

std::vector<Vec3> SampleWalkableOrigins(Vec3 Center, const IWorldTracer& Tracer, float Radius) {
    std::vector<Vec3> Spots;
    const std::size_t MaxSpots = (Radius > 140.0f) ? 17u : 9u;
    Spots.reserve(MaxSpots);
    Spots.push_back(Center);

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
            // 1. Horizontal path must not be blocked by a wall.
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
            // 3. Must have standing head clearance (72u).
            const Vec3 HeadStart{FloorHit.EndPos.X, FloorHit.EndPos.Y, FloorHit.EndPos.Z + 8.0f};
            const Vec3 HeadEnd{FloorHit.EndPos.X, FloorHit.EndPos.Y, FloorHit.EndPos.Z + 72.0f};
            if (const auto HeadHit = Tracer.TraceHull(HeadStart, HeadEnd, 0.0f);
                HeadHit.Fraction < 0.99f) {
                continue;
            }
            Spots.push_back(Vec3{FloorHit.EndPos.X, FloorHit.EndPos.Y, FloorHit.EndPos.Z + 1.0f});
        }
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
    std::atomic<int> HitsFound{0};
    std::mutex ResultsMutex;
    std::vector<TrialResult> AllBest;

    auto WorkerFn = [&]() {
        while (!CancelFlag.load(std::memory_order_acquire)) {
            if (HitsFound.load(std::memory_order_acquire) >= 2) {
                break;
            }
            const std::size_t Idx = NextSpot.fetch_add(1, std::memory_order_acq_rel);
            if (Idx >= Spots.size()) {
                break;
            }

            OptimizerConfig OptCfg{};
            OptCfg.Tolerance = Config.Tolerance;
            OptCfg.Budget = Config.BudgetPerSpot;
            OptCfg.YawMarginDeg = Config.YawMarginDeg;
            OptCfg.StaticOnly = Config.StaticOnly;

            SmokeOptimizer Opt(Spots[Idx], Target, OptCfg);
            double BestSeen = kTimeoutLoss;
            int TrialsSinceImprove = 0;

            while (!CancelFlag.load(std::memory_order_acquire) &&
                   Opt.GetPhase() != SearchPhase::Done) {
                const auto Spec = Opt.SuggestNext();
                if (!Spec.has_value()) {
                    break;
                }
                float FlightSec = 0.0f;
                const auto Landing = SimulateSmoke(*Spec, Tracer, &FlightSec);
                const bool TimedOut = !Landing.has_value();
                const double Loss = TimedOut ? kTimeoutLoss : ComputeLoss(*Landing, Target);
                Opt.Observe(TrialResult{*Spec, Landing, Loss, TimedOut, FlightSec});
                if (Loss + 1.0 < BestSeen) {
                    BestSeen = Loss;
                    TrialsSinceImprove = 0;
                } else {
                    ++TrialsSinceImprove;
                }
                if (BestSeen <= OptCfg.Tolerance ||
                    (Opt.GetTrialCount() >= 80 && TrialsSinceImprove >= 120)) {
                    break;
                }
            }

            TotalTrials.fetch_add(Opt.GetTrialCount(), std::memory_order_acq_rel);
            SpotsDone.fetch_add(1, std::memory_order_acq_rel);

            if (CancelFlag.load(std::memory_order_acquire)) {
                break;
            }
            if (const auto Best = Opt.GetBestResult(); Best.has_value() && !Best->TimedOut) {
                const TrialResult Refined =
                    RefineLineup(*Best, Target, Tracer, 32, OptCfg.Tolerance);
                if (Refined.Loss <= OptCfg.Tolerance) {
                    HitsFound.fetch_add(1, std::memory_order_acq_rel);
                }
                std::scoped_lock Lock(ResultsMutex);
                AllBest.push_back(Refined);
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

    std::sort(AllBest.begin(), AllBest.end(),
              [](const TrialResult& A, const TrialResult& B) { return A.Loss < B.Loss; });

    const std::size_t Keep = std::min<std::size_t>(
        AllBest.size(), static_cast<std::size_t>(std::max(1, Config.MaxCandidates)));
    Result.TopCandidates.assign(AllBest.begin(),
                                AllBest.begin() + static_cast<std::ptrdiff_t>(Keep));
    Result.TotalTrials = TotalTrials.load(std::memory_order_acquire);
    Result.SpotsSearched = SpotsDone.load(std::memory_order_acquire);
    return Result;
}

} // namespace Smokes::Optimizer
