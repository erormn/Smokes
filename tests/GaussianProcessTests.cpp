#include "Optimizer/Acquisition.hpp"
#include "Optimizer/GaussianProcess.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>

using Catch::Approx;
using namespace Smokes::Optimizer;

TEST_CASE("GaussianProcess fits 1D quadratic and predicts low variance near samples",
          "[Optimizer]") {
    GaussianProcess Gp(1.5, 1e-4);
    std::vector<Eigen::VectorXd> Samples;
    std::vector<double> Losses;
    for (double X : {-2.0, -1.0, 0.0, 1.0, 2.0}) {
        Eigen::VectorXd V(1);
        V << X;
        Samples.push_back(V);
        Losses.push_back(X * X);
    }

    REQUIRE(Gp.Fit(Samples, Losses));

    Eigen::VectorXd Near(1);
    Near << 0.0;
    auto PredNear = Gp.Predict(Near);
    REQUIRE(PredNear.has_value());
    REQUIRE(PredNear->Mean == Approx(0.0).margin(0.05));
    REQUIRE(PredNear->StdDev < 0.05);

    Eigen::VectorXd Far(1);
    Far << 5.0;
    auto PredFar = Gp.Predict(Far);
    REQUIRE(PredFar.has_value());
    REQUIRE(PredFar->StdDev > PredNear->StdDev);
}

TEST_CASE("GaussianProcess handles duplicate samples without NaN or Cholesky failure",
          "[Optimizer]") {
    GaussianProcess Gp(1.0, 1e-4);
    Eigen::VectorXd P(2);
    P << 1.0, 2.0;
    std::vector<Eigen::VectorXd> Samples = {P, P, P};
    std::vector<double> Losses = {10.0, 10.0, 10.5};

    REQUIRE(Gp.Fit(Samples, Losses));
    auto Pred = Gp.Predict(P);
    REQUIRE(Pred.has_value());
    REQUIRE(std::isfinite(Pred->Mean));
    REQUIRE(std::isfinite(Pred->StdDev));
    REQUIRE(Pred->StdDev >= 0.0);
}

TEST_CASE("GaussianProcess rejects NaN or Inf inputs cleanly", "[Optimizer]") {
    GaussianProcess Gp(1.0, 1e-4);
    Eigen::VectorXd P(1);
    P << 1.0;
    std::vector<Eigen::VectorXd> Samples = {P};
    std::vector<double> BadLosses = {std::numeric_limits<double>::quiet_NaN()};
    REQUIRE_FALSE(Gp.Fit(Samples, BadLosses));
}

TEST_CASE("ExpectedImprovement handles zero std and prefers better mean", "[Optimizer]") {
    REQUIRE(ExpectedImprovement(Prediction{5.0, 0.0}, 10.0) == Approx(0.0));

    const double EiBetter = ExpectedImprovement(Prediction{5.0, 1.0}, 10.0);
    const double EiWorse = ExpectedImprovement(Prediction{12.0, 1.0}, 10.0);
    REQUIRE(EiBetter > EiWorse);
    REQUIRE(EiBetter > 0.0);
}

TEST_CASE("GaussianProcess scales predictive StdDev with target Y variance", "[Optimizer]") {
    GaussianProcess Gp(0.15, 1e-3);
    std::vector<Eigen::VectorXd> Samples;
    std::vector<double> Losses = {100.0, 500.0, 1200.0, 2000.0};
    for (double X : {0.0, 0.25, 0.5, 1.0}) {
        Eigen::VectorXd V(1);
        V << X;
        Samples.push_back(V);
    }

    REQUIRE(Gp.Fit(Samples, Losses));

    Eigen::VectorXd Far(1);
    Far << 0.75;
    auto PredFar = Gp.Predict(Far);
    REQUIRE(PredFar.has_value());
    // Unscaled GP returns StdDev <= 1.0 even though Y spans 100..2000 (std ~730).
    REQUIRE(PredFar->StdDev > 50.0);
    REQUIRE(ExpectedImprovement(*PredFar, 100.0) > 0.1);
}
