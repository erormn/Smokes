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
    [[nodiscard]] virtual TraceHit TraceHull(
        Vec3 Start,
        Vec3 End,
        float HalfExtent) const noexcept = 0;
};

[[nodiscard]] std::optional<Vec3> SimulateSmoke(
    const ThrowSpec& Spec,
    const IWorldTracer& Tracer) noexcept;

} // namespace Smokes::Optimizer
