#pragma once

#include "Common/Types.hpp"

#include <optional>

namespace Smokes::Optimizer {

struct TraceHit {
    Vec3 EndPos{};
    Vec3 Normal{0.0f, 0.0f, 1.0f};
    float Fraction = 1.0f;
};

class IWorldTracer {
public:
    virtual ~IWorldTracer() = default;
    [[nodiscard]] virtual TraceHit TraceHull(Vec3 Start, Vec3 End,
                                             float HalfExtent) const noexcept = 0;
};

[[nodiscard]] std::optional<Vec3> SimulateSmoke(const ThrowSpec& Spec, const IWorldTracer& Tracer,
                                                float* OutFlightSeconds = nullptr) noexcept;

[[nodiscard]] TrialResult RefineLineup(const TrialResult& InitialBest, Vec3 Target,
                                       const IWorldTracer& Tracer, int MaxEvals = 32,
                                       double Tolerance = 25.0) noexcept;

} // namespace Smokes::Optimizer
