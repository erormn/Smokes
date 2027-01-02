#pragma once

#include "AuditTypes.hpp"
#include "Optimizer/GrenadeSim.hpp"

namespace Smokes::Audit {

[[nodiscard]] LandmarkReport ProbeAimLandmark(Vec3 EyeOrigin, Angle Aim,
                                              const Optimizer::IWorldTracer& Tracer) noexcept;

[[nodiscard]] float ProbeStandAnchorDist(Vec3 FeetOrigin,
                                         const Optimizer::IWorldTracer& Tracer) noexcept;

} // namespace Smokes::Audit
