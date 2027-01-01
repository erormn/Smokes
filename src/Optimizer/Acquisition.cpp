#include "Optimizer/Acquisition.hpp"

#include <algorithm>
#include <cmath>

namespace Smokes::Optimizer {

namespace {
constexpr double kInvSqrt2 = 0.70710678118654752440;
constexpr double kInvSqrt2Pi = 0.39894228040143267794;

[[nodiscard]] double NormalCdf(double Z) noexcept {
    return 0.5 * std::erfc(-Z * kInvSqrt2);
}

[[nodiscard]] double NormalPdf(double Z) noexcept {
    return kInvSqrt2Pi * std::exp(-0.5 * Z * Z);
}
} // namespace

double ExpectedImprovement(const Prediction& Pred, double BestLoss, double Xi) noexcept {
    if (Pred.StdDev <= 1e-12) {
        return 0.0;
    }
    const double Improvement = BestLoss - Pred.Mean - Xi;
    const double Z = Improvement / Pred.StdDev;
    return std::max(0.0, Improvement * NormalCdf(Z) + Pred.StdDev * NormalPdf(Z));
}

} // namespace Smokes::Optimizer
