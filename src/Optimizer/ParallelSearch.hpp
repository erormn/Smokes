#pragma once

#include "Common/Types.hpp"
#include "Optimizer/GrenadeSim.hpp"

#include <atomic>
#include <vector>

namespace Smokes::Optimizer {

struct ParallelSearchConfig {
    double Tolerance = 25.0;
    int BudgetPerSpot = 260;
    float SpotRadius = 96.0f;
    float YawMarginDeg = 45.0f;
    int MaxCandidates = 5;
    int WorkerCount = 0;
    bool StaticOnly = true;
};

struct ParallelSearchResult {
    std::vector<TrialResult> TopCandidates;
    int TotalTrials = 0;
    int SpotsSearched = 0;
};

[[nodiscard]] std::vector<Vec3> SampleWalkableOrigins(Vec3 Center, const IWorldTracer& Tracer,
                                                      float Radius = 96.0f);

[[nodiscard]] ParallelSearchResult RunParallelSearch(Vec3 Origin, Vec3 Target,
                                                     const IWorldTracer& Tracer,
                                                     const ParallelSearchConfig& Config,
                                                     const std::atomic<bool>& CancelFlag);

} // namespace Smokes::Optimizer
