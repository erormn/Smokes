#pragma once

#include "Map/MapGeometry.hpp"
#include "Optimizer/GrenadeSim.hpp"
#include "Optimizer/ParallelSearch.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace Smokes::Testing {

enum class RuleSeverity {
    Warn,
    Error,
};

struct RuleResult {
    bool Passed = true;
    std::string Detail;
};

struct LineupScenario {
    std::string Name;
    std::string MapName;
    Vec3 EyeOrigin{};
    Vec3 Target{};
};

struct AuditMetrics {
    double Loss = kTimeoutLoss;
    float FlightSeconds = 0.0f;
    int Aim02 = 0; // 0..4 pass at +-0.2 deg
    int Aim05 = 0; // 0..4 pass at +-0.5 deg
    int Aim10 = 0; // 0..4 pass at +-1.0 deg
    int Pos4 = 0;  // 0..4 pass at +-4u XY
    int Pos8 = 0;  // 0..4 pass at +-8u XY
    bool Deterministic = false;
    std::string Cs2Command;
};

struct QualityRule {
    std::string Name;
    RuleSeverity Severity = RuleSeverity::Error;
    std::function<RuleResult(const LineupScenario&, const TrialResult&, const AuditMetrics&)> Check;
};

struct ScenarioAuditResult {
    LineupScenario Scenario;
    bool Found = false;
    TrialResult Best{};
    AuditMetrics Metrics{};
    std::vector<std::pair<std::string, RuleResult>> Failures;
    std::vector<std::pair<std::string, RuleResult>> Warnings;
};

struct AuditReport {
    std::vector<ScenarioAuditResult> Scenarios;
    int TotalFailures = 0;
    int TotalWarnings = 0;
};

[[nodiscard]] inline const char* ButtonLabel(ButtonMode Btn) noexcept {
    switch (Btn) {
    case ButtonMode::Lmb:
        return "LMB";
    case ButtonMode::LmbRmb:
        return "LMB+RMB";
    case ButtonMode::Rmb:
        return "RMB";
    }
    return "?";
}

[[nodiscard]] inline const char* MoveLabel(MoveMode Move) noexcept {
    switch (Move) {
    case MoveMode::Stand:
        return "Stand";
    case MoveMode::Jump:
        return "Jump";
    case MoveMode::WJump:
        return "WJump";
    case MoveMode::Run:
        return "Run";
    case MoveMode::RunJump:
        return "RunJump";
    }
    return "?";
}

[[nodiscard]] inline int CountAimRingPasses(const ThrowSpec& Spec, Vec3 Target,
                                            const Optimizer::IWorldTracer& Tracer, float Deg,
                                            double Limit) noexcept {
    const Angle Offs[4] = {{Deg, 0.0f}, {-Deg, 0.0f}, {0.0f, Deg}, {0.0f, -Deg}};
    int Pass = 0;
    for (const auto& Off : Offs) {
        ThrowSpec P = Spec;
        P.ViewAngle.Pitch = std::clamp(P.ViewAngle.Pitch + Off.Pitch, -85.0f, 8.0f);
        P.ViewAngle.Yaw = NormalizeYaw(P.ViewAngle.Yaw + Off.Yaw);
        if (const auto L = Optimizer::SimulateSmoke(P, Tracer);
            L.has_value() && ComputeLoss(*L, Target) <= Limit) {
            ++Pass;
        }
    }
    return Pass;
}

[[nodiscard]] inline int CountPosJitterPasses(const ThrowSpec& Spec, Vec3 Target,
                                              const Optimizer::IWorldTracer& Tracer, float OffsetU,
                                              double Limit) noexcept {
    const Vec3 Offs[4] = {
        {OffsetU, 0.0f, 0.0f},
        {-OffsetU, 0.0f, 0.0f},
        {0.0f, OffsetU, 0.0f},
        {0.0f, -OffsetU, 0.0f},
    };
    int Pass = 0;
    for (const auto& Off : Offs) {
        ThrowSpec P = Spec;
        P.Origin.X += Off.X;
        P.Origin.Y += Off.Y;
        P.Origin.Z += Off.Z;
        if (const auto L = Optimizer::SimulateSmoke(P, Tracer);
            L.has_value() && ComputeLoss(*L, Target) <= Limit) {
            ++Pass;
        }
    }
    return Pass;
}

[[nodiscard]] inline AuditMetrics ComputeAuditMetrics(const TrialResult& Best, Vec3 Target,
                                                      const Optimizer::IWorldTracer& Tracer,
                                                      double Tolerance) {
    AuditMetrics M{};
    M.Loss = Best.Loss;
    M.FlightSeconds = Best.FlightSeconds;

    const double StabLim = Tolerance * 1.5;
    M.Aim02 = CountAimRingPasses(Best.Spec, Target, Tracer, 0.2f, StabLim);
    M.Aim05 = CountAimRingPasses(Best.Spec, Target, Tracer, 0.5f, StabLim);
    M.Aim10 = CountAimRingPasses(Best.Spec, Target, Tracer, 1.0f, StabLim);
    M.Pos4 = CountPosJitterPasses(Best.Spec, Target, Tracer, 4.0f, StabLim);
    M.Pos8 = CountPosJitterPasses(Best.Spec, Target, Tracer, 8.0f, StabLim);

    if (Best.DetonationPos.has_value()) {
        const auto Replay = Optimizer::SimulateSmoke(Best.Spec, Tracer);
        M.Deterministic =
            Replay.has_value() && ComputeLoss(*Replay, *Best.DetonationPos) <= 0.01;
    }

    std::ostringstream Cmd;
    Cmd << std::fixed << std::setprecision(2) << "setpos_exact " << Best.Spec.Origin.X << " "
        << Best.Spec.Origin.Y << " " << (Best.Spec.Origin.Z - 64.0f) << "; setang "
        << Best.Spec.ViewAngle.Pitch << " " << Best.Spec.ViewAngle.Yaw << " 0";
    M.Cs2Command = Cmd.str();
    return M;
}

// --- Built-in extensible quality rules ---

[[nodiscard]] inline QualityRule MaxLossRule(double MaxU,
                                             RuleSeverity Sev = RuleSeverity::Error) {
    return {"MaxLoss", Sev,
            [MaxU](const LineupScenario&, const TrialResult&, const AuditMetrics& M) -> RuleResult {
                if (M.Loss <= MaxU) {
                    return {true, ""};
                }
                std::ostringstream Os;
                Os << std::fixed << std::setprecision(1) << "Loss " << M.Loss << "u > " << MaxU
                   << "u";
                return {false, Os.str()};
            }};
}

[[nodiscard]] inline QualityRule MinAim02Rule(int MinPass,
                                              RuleSeverity Sev = RuleSeverity::Error) {
    return {"Aim(+-0.2deg)", Sev,
            [MinPass](const LineupScenario&, const TrialResult&,
                      const AuditMetrics& M) -> RuleResult {
                if (M.Aim02 >= MinPass) {
                    return {true, ""};
                }
                return {false, "Aim02 " + std::to_string(M.Aim02) + "/4 < " +
                                   std::to_string(MinPass) + "/4"};
            }};
}

[[nodiscard]] inline QualityRule MinAim05Rule(int MinPass,
                                              RuleSeverity Sev = RuleSeverity::Warn) {
    return {"Aim(+-0.5deg)", Sev,
            [MinPass](const LineupScenario&, const TrialResult&,
                      const AuditMetrics& M) -> RuleResult {
                if (M.Aim05 >= MinPass) {
                    return {true, ""};
                }
                return {false, "Aim05 " + std::to_string(M.Aim05) + "/4 < " +
                                   std::to_string(MinPass) + "/4"};
            }};
}

[[nodiscard]] inline QualityRule MinPos4Rule(int MinPass,
                                             RuleSeverity Sev = RuleSeverity::Error) {
    return {"Pos(+-4u)", Sev,
            [MinPass](const LineupScenario&, const TrialResult&,
                      const AuditMetrics& M) -> RuleResult {
                if (M.Pos4 >= MinPass) {
                    return {true, ""};
                }
                return {false, "Pos4 " + std::to_string(M.Pos4) + "/4 < " +
                                   std::to_string(MinPass) + "/4"};
            }};
}

[[nodiscard]] inline QualityRule MaxFlightRule(float MaxSec,
                                               RuleSeverity Sev = RuleSeverity::Warn) {
    return {"FlightTime", Sev,
            [MaxSec](const LineupScenario&, const TrialResult&,
                     const AuditMetrics& M) -> RuleResult {
                if (M.FlightSeconds <= MaxSec) {
                    return {true, ""};
                }
                std::ostringstream Os;
                Os << std::fixed << std::setprecision(1) << "Flight " << M.FlightSeconds << "s > "
                   << MaxSec << "s";
                return {false, Os.str()};
            }};
}

[[nodiscard]] inline QualityRule DeterminismRule(RuleSeverity Sev = RuleSeverity::Error) {
    return {"Deterministic", Sev,
            [](const LineupScenario&, const TrialResult&, const AuditMetrics& M) -> RuleResult {
                return {M.Deterministic, M.Deterministic ? "" : "Replay diverged from cached pos"};
            }};
}

[[nodiscard]] inline AuditReport RunLineupAudit(const Map::MapGeometry& Geo,
                                                const std::vector<LineupScenario>& Scenarios,
                                                const std::vector<QualityRule>& Rules,
                                                const Optimizer::ParallelSearchConfig& Cfg,
                                                std::ostream& Out = std::cout) {
    AuditReport Report{};
    const std::atomic<bool> Cancel{false};

    Out << "\n[Lineup Audit | SpotRadius=" << Cfg.SpotRadius << "u | Tol=" << Cfg.Tolerance
        << "u | Scenarios=" << Scenarios.size() << " | Rules=" << Rules.size() << "]\n";

    for (const auto& S : Scenarios) {
        ScenarioAuditResult Sr{};
        Sr.Scenario = S;
        const auto Res = Optimizer::RunParallelSearch(S.EyeOrigin, S.Target, Geo, Cfg, Cancel);
        if (Res.TopCandidates.empty() || Res.TopCandidates.front().TimedOut) {
            Sr.Found = false;
            Sr.Failures.push_back({"Found", {false, "No valid lineup found"}});
            ++Report.TotalFailures;
            Out << "  [FAIL] " << S.Name << " — no valid lineup\n";
            Report.Scenarios.push_back(std::move(Sr));
            continue;
        }

        Sr.Found = true;
        Sr.Best = Res.TopCandidates.front();
        Sr.Metrics = ComputeAuditMetrics(Sr.Best, S.Target, Geo, Cfg.Tolerance);

        for (const auto& Rule : Rules) {
            const auto R = Rule.Check(S, Sr.Best, Sr.Metrics);
            if (!R.Passed) {
                if (Rule.Severity == RuleSeverity::Error) {
                    Sr.Failures.emplace_back(Rule.Name, R);
                    ++Report.TotalFailures;
                } else {
                    Sr.Warnings.emplace_back(Rule.Name, R);
                    ++Report.TotalWarnings;
                }
            }
        }

        const char* Tag = !Sr.Failures.empty() ? "FAIL" : (!Sr.Warnings.empty() ? "WARN" : "PASS");
        Out << std::fixed << std::setprecision(1) << "  [" << Tag << "] " << S.Name << "\n"
            << "    Mode=" << ButtonLabel(Sr.Best.Spec.Mode.Button) << "+"
            << MoveLabel(Sr.Best.Spec.Mode.Move) << " | Loss=" << Sr.Metrics.Loss
            << "u | Flight=" << Sr.Metrics.FlightSeconds << "s"
            << " | Aim(0.2/0.5/1.0)=" << Sr.Metrics.Aim02 << "/4, " << Sr.Metrics.Aim05 << "/4, "
            << Sr.Metrics.Aim10 << "/4"
            << " | Pos(4u/8u)=" << Sr.Metrics.Pos4 << "/4, " << Sr.Metrics.Pos8 << "/4\n"
            << "    CS2: " << Sr.Metrics.Cs2Command << "\n";
        for (const auto& [Name, ResItem] : Sr.Failures) {
            Out << "    ! FAIL [" << Name << "]: " << ResItem.Detail << "\n";
        }
        for (const auto& [Name, ResItem] : Sr.Warnings) {
            Out << "    ~ WARN [" << Name << "]: " << ResItem.Detail << "\n";
        }

        Report.Scenarios.push_back(std::move(Sr));
    }

    Out << "  Summary: " << Report.TotalFailures << " failure(s), " << Report.TotalWarnings
        << " warning(s)\n";
    return Report;
}

} // namespace Smokes::Testing
