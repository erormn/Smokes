#pragma once

#include "AuditTypes.hpp"
#include "Optimizer/GrenadeSim.hpp"

#include <memory>
#include <string_view>
#include <vector>

namespace Smokes::Audit {

struct AuditContext {
    Scenario Item{};
    TrialResult Best{};
    const std::vector<TrialResult>* AllCandidates = nullptr;
    const Optimizer::IWorldTracer* Tracer = nullptr;
    double Tolerance = 25.0;
    LandmarkReport Landmark{};
    RobustnessReport Robustness{};
};

class IAuditCheck {
public:
    virtual ~IAuditCheck() = default;
    [[nodiscard]] virtual std::string_view Name() const noexcept = 0;
    [[nodiscard]] virtual CheckResult Evaluate(const AuditContext& Ctx) const = 0;
};

class CheckRegistry {
public:
    void Add(std::unique_ptr<IAuditCheck> Check);
    [[nodiscard]] std::vector<NamedCheckResult> RunAll(const AuditContext& Ctx) const;
    [[nodiscard]] std::size_t Size() const noexcept { return Checks_.size(); }

private:
    std::vector<std::unique_ptr<IAuditCheck>> Checks_;
};

[[nodiscard]] RobustnessReport ComputeRobustness(const ThrowSpec& Spec, Vec3 Target,
                                                 const Optimizer::IWorldTracer& Tracer,
                                                 double Tolerance) noexcept;

[[nodiscard]] CheckRegistry CreateDefaultCheckRegistry();

} // namespace Smokes::Audit
