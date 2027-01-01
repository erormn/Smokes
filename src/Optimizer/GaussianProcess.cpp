#include "Optimizer/GaussianProcess.hpp"

#include <algorithm>
#include <cmath>

namespace Smokes::Optimizer {

namespace {
constexpr double kSqrt3 = 1.7320508075688772935;
constexpr double kMinNoiseVar = 1e-6;
} // namespace

double GaussianProcess::ComputeMatern32(const Eigen::VectorXd& A,
                                        const Eigen::VectorXd& B) const noexcept {
    const double Dist = (A - B).norm();
    const double LengthScale =
        (std::isfinite(m_LengthScale) && m_LengthScale > 1e-6) ? m_LengthScale : 1e-6;
    const double Scaled = kSqrt3 * Dist / LengthScale;
    return (1.0 + Scaled) * std::exp(-Scaled);
}

bool GaussianProcess::Fit(std::span<const Eigen::VectorXd> Samples,
                          std::span<const double> Losses) noexcept {
    if (Samples.empty() || Samples.size() != Losses.size()) {
        m_IsFitted = false;
        return false;
    }

    const Eigen::Index N = static_cast<Eigen::Index>(Samples.size());
    const Eigen::Index D = Samples[0].size();
    if (D <= 0) {
        m_IsFitted = false;
        return false;
    }

    m_TrainX.resize(D, N);
    Eigen::VectorXd Y(N);
    for (Eigen::Index I = 0; I < N; ++I) {
        const auto& Sample = Samples[static_cast<std::size_t>(I)];
        const double Loss = Losses[static_cast<std::size_t>(I)];
        if (Sample.size() != D || !Sample.allFinite() || !std::isfinite(Loss)) {
            m_IsFitted = false;
            return false;
        }
        m_TrainX.col(I) = Sample;
        Y(I) = Loss;
    }

    m_MeanOffset = Y.mean();
    const Eigen::VectorXd YCentered = Y.array() - m_MeanOffset;
    const double RawStd = std::sqrt(YCentered.squaredNorm() / static_cast<double>(N));
    m_StdScale = (std::isfinite(RawStd) && RawStd > 1e-6) ? RawStd : 1.0;
    const Eigen::VectorXd YNorm = YCentered / m_StdScale;

    Eigen::MatrixXd K(N, N);
    const double Jitter =
        (std::isfinite(m_NoiseVar) && m_NoiseVar > kMinNoiseVar) ? m_NoiseVar : kMinNoiseVar;
    for (Eigen::Index I = 0; I < N; ++I) {
        K(I, I) = 1.0 + Jitter;
        for (Eigen::Index J = I + 1; J < N; ++J) {
            const double Val = ComputeMatern32(m_TrainX.col(I), m_TrainX.col(J));
            K(I, J) = Val;
            K(J, I) = Val;
        }
    }

    m_Cholesky.compute(K);
    if (m_Cholesky.info() != Eigen::Success) {
        // Fallback: increase diagonal jitter once if near-singular.
        K.diagonal().array() += 1e-3;
        m_Cholesky.compute(K);
        if (m_Cholesky.info() != Eigen::Success) {
            m_IsFitted = false;
            return false;
        }
    }

    m_Alpha = m_Cholesky.solve(YNorm);
    m_IsFitted = true;
    return true;
}

std::optional<Prediction> GaussianProcess::Predict(const Eigen::VectorXd& Point) const noexcept {
    if (!m_IsFitted || Point.size() != m_TrainX.rows()) {
        return std::nullopt;
    }

    const Eigen::Index N = m_TrainX.cols();
    Eigen::VectorXd KStar(N);
    for (Eigen::Index I = 0; I < N; ++I) {
        KStar(I) = ComputeMatern32(Point, m_TrainX.col(I));
    }

    const double Mean = m_MeanOffset + m_StdScale * KStar.dot(m_Alpha);
    const Eigen::VectorXd V = m_Cholesky.matrixL().solve(KStar);
    const double Var = std::max(0.0, 1.0 - V.squaredNorm());
    return Prediction{Mean, m_StdScale * std::sqrt(Var)};
}

} // namespace Smokes::Optimizer
