#pragma once

#include "Optimizer/GaussianProcess.hpp"

namespace Smokes::Optimizer {

[[nodiscard]] double ExpectedImprovement(const Prediction& Pred, double BestLoss,
                                         double Xi = 0.01) noexcept;

} // namespace Smokes::Optimizer
