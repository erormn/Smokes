#pragma once

#include <Eigen/Cholesky>
#include <Eigen/Core>
#include <optional>
#include <span>

namespace Smokes::Optimizer {

struct Prediction {
    double Mean = 0.0;
    double StdDev = 0.0;
};

class GaussianProcess {
public:
    explicit GaussianProcess(double LengthScale = 1.0, double NoiseVar = 1e-4) noexcept
        : m_LengthScale(LengthScale), m_NoiseVar(NoiseVar) {}

    [[nodiscard]] bool Fit(std::span<const Eigen::VectorXd> Samples,
                           std::span<const double> Losses) noexcept;

    [[nodiscard]] std::optional<Prediction> Predict(const Eigen::VectorXd& Point) const noexcept;

private:
    [[nodiscard]] double ComputeMatern32(const Eigen::VectorXd& A,
                                         const Eigen::VectorXd& B) const noexcept;

    double m_LengthScale;
    double m_NoiseVar;
    double m_MeanOffset = 0.0;
    double m_StdScale = 1.0;
    bool m_IsFitted = false;
    Eigen::MatrixXd m_TrainX;
    Eigen::VectorXd m_Alpha;
    Eigen::LLT<Eigen::MatrixXd> m_Cholesky;
};

} // namespace Smokes::Optimizer
