#include "AuditChecks.hpp"
#include "AuditTypes.hpp"
#include "LandmarkProbe.hpp"
#include "Map/MapGeometry.hpp"
#include "Optimizer/ParallelSearch.hpp"
#include "ReplayRunner.hpp"
#include "ReportWriters.hpp"

#include <atomic>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace Smokes;
using namespace Smokes::Audit;

struct CliOptions {
    std::filesystem::path MapPath;
    std::string Suite;
    std::filesystem::path ScenariosCsv;
    std::filesystem::path ReplayCsv;
    std::filesystem::path OutDir = "audit_out";
    std::filesystem::path BaselinePath;
    bool SaveBaseline = false;
    bool FailOnRegression = false;
    float SpotRadius = 150.0f;
    double Tolerance = 25.0;
};

[[nodiscard]] bool ParseArgs(int Argc, char** Argv, CliOptions& Opt) {
    for (int I = 1; I < Argc; ++I) {
        const std::string Arg = Argv[I];
        auto Next = [&]() -> std::string {
            return (I + 1 < Argc) ? std::string(Argv[++I]) : std::string{};
        };
        if (Arg == "--map") {
            Opt.MapPath = Next();
        } else if (Arg == "--suite") {
            Opt.Suite = Next();
        } else if (Arg == "--scenarios") {
            Opt.ScenariosCsv = Next();
        } else if (Arg == "--replay") {
            Opt.ReplayCsv = Next();
        } else if (Arg == "--out") {
            Opt.OutDir = Next();
        } else if (Arg == "--baseline") {
            Opt.BaselinePath = Next();
        } else if (Arg == "--save-baseline") {
            Opt.SaveBaseline = true;
        } else if (Arg == "--fail-on-regression") {
            Opt.FailOnRegression = true;
        } else if (Arg == "--radius") {
            Opt.SpotRadius = std::stof(Next());
        } else if (Arg == "--tol") {
            Opt.Tolerance = std::stod(Next());
        } else if (Arg == "--help" || Arg == "-h") {
            return false;
        }
    }
    return !Opt.MapPath.empty();
}

[[nodiscard]] std::vector<Scenario> BuiltInSuite(const std::string& SuiteName) {
    if (SuiteName == "dust2") {
        return {
            {"Dust2 T-Spawn -> Xbox", "de_dust2", {-299.97f, -1163.97f, 77.68f}, {-304.31f, 1429.91f, -27.97f}},
            {"Dust2 T-Spawn -> Long Corner", "de_dust2", {-299.97f, -1163.96f, 77.68f}, {708.36f, 563.22f, 0.57f}},
            {"Dust2 Elevator -> Long Doors", "de_dust2", {1004.97f, 2379.97f, 27.47f}, {539.07f, 650.85f, 1.42f}},
            {"Dust2 Long A -> A-Ramp", "de_dust2", {953.48f, 1035.20f, 0.21f}, {1146.50f, 2150.62f, 3.57f}},
            {"Dust2 T-Spawn -> Double Doors", "de_dust2", {-420.18f, -840.51f, 93.78f}, {-406.9f, 1633.0f, -126.1f}},
        };
    }
    if (SuiteName == "ancient") {
        return {
            {"Ancient Mid -> Donut", "de_ancient", {880.58f, 237.31f, 130.0f}, {578.40f, 1687.88f, 408.56f}},
            {"Ancient Mid -> Elbow", "de_ancient", {986.98f, 343.71f, 125.73f}, {642.10f, 43.01f, 305.0f}},
        };
    }
    return {};
}

[[nodiscard]] std::string FormatCs2Command(const ThrowSpec& Spec) {
    std::ostringstream Os;
    Os << std::fixed << std::setprecision(2) << "setpos_exact " << Spec.Origin.X << " "
       << Spec.Origin.Y << " " << (Spec.Origin.Z - 64.0f) << "; setang " << Spec.ViewAngle.Pitch
       << " " << Spec.ViewAngle.Yaw << " 0";
    return Os.str();
}

} // namespace

int main(int Argc, char** Argv) {
    CliOptions Opt{};
    if (!ParseArgs(Argc, Argv, Opt)) {
        std::cerr << "Usage: SmokeFishAudit --map <file.s2mg> [--suite dust2|ancient] "
                     "[--scenarios <file.csv>] [--replay <file.csv>] [--out <dir>] "
                     "[--baseline <file.json>] [--save-baseline] [--fail-on-regression] "
                     "[--radius 150]\n";
        return 2;
    }

    const auto GeoOpt = Map::MapGeometry::LoadFromFile(Opt.MapPath);
    if (!GeoOpt.has_value()) {
        std::cerr << "Failed to load map: " << Opt.MapPath.string() << "\n";
        return 1;
    }
    const auto& Geo = *GeoOpt;

    AuditReport Report{};
    Report.MapName = Opt.MapPath.stem().string();
    Report.SpotRadius = Opt.SpotRadius;
    Report.Tolerance = Opt.Tolerance;

    const auto Registry = CreateDefaultCheckRegistry();
    auto Scenarios = BuiltInSuite(Opt.Suite);
    if (!Opt.ScenariosCsv.empty()) {
        auto LoadedScenarios = LoadScenariosCsv(Opt.ScenariosCsv);
        Scenarios.insert(Scenarios.end(), std::make_move_iterator(LoadedScenarios.begin()),
                         std::make_move_iterator(LoadedScenarios.end()));
    }

    Optimizer::ParallelSearchConfig Cfg{};
    Cfg.Tolerance = Opt.Tolerance;
    Cfg.BudgetPerSpot = 260;
    Cfg.SpotRadius = Opt.SpotRadius;
    Cfg.MaxCandidates = 8;
    Cfg.StaticOnly = true;

    const std::atomic<bool> Cancel{false};
    for (const auto& S : Scenarios) {
        ScenarioAudit Sa{};
        Sa.Item = S;
        const auto Res = Optimizer::RunParallelSearch(S.EyeOrigin, S.Target, Geo, Cfg, Cancel);
        if (!Res.TopCandidates.empty() && !Res.TopCandidates.front().TimedOut) {
            Sa.Found = true;
            Sa.Best = Res.TopCandidates.front();
            Sa.Landmark = ProbeAimLandmark(Sa.Best.Spec.Origin, Sa.Best.Spec.ViewAngle, Geo);
            const Vec3 Feet{Sa.Best.Spec.Origin.X, Sa.Best.Spec.Origin.Y,
                            Sa.Best.Spec.Origin.Z - 64.0f};
            Sa.Landmark.StandAnchorDist = ProbeStandAnchorDist(Feet, Geo);
            Sa.Robustness = ComputeRobustness(Sa.Best.Spec, S.Target, Geo, Opt.Tolerance);
            Sa.Cs2Command = FormatCs2Command(Sa.Best.Spec);

            AuditContext Ctx{};
            Ctx.Item = S;
            Ctx.Best = Sa.Best;
            Ctx.AllCandidates = &Res.TopCandidates;
            Ctx.Tracer = &Geo;
            Ctx.Tolerance = Opt.Tolerance;
            Ctx.Landmark = Sa.Landmark;
            Ctx.Robustness = Sa.Robustness;
            Sa.Checks = Registry.RunAll(Ctx);
        }
        std::cout << "[" << StatusLabel(Sa.OverallStatus()) << "] " << S.Name;
        if (Sa.Found) {
            std::cout << std::fixed << std::setprecision(1) << " | "
                      << ButtonLabel(Sa.Best.Spec.Mode.Button) << "+"
                      << MoveLabel(Sa.Best.Spec.Mode.Move) << " | Loss=" << Sa.Best.Loss
                      << "u | P(hit)=" << (Sa.Robustness.HitProbability * 100.0) << "%"
                      << " | Landmark=" << (Sa.Landmark.HasLandmark ? "OK" : "SKY");
        }
        std::cout << "\n";
        Report.Scenarios.push_back(std::move(Sa));
    }

    if (!Opt.ReplayCsv.empty()) {
        const auto Loaded = LoadGroundTruthCsv(Opt.ReplayCsv);
        Report.Replay = RunGroundTruthReplay(Loaded, Geo);
        std::cout << "[Replay] " << Report.Replay.TotalRows << " rows ("
                  << Report.Replay.SkippedRows << " skipped)\n";
        for (const auto& M : Report.Replay.PerMode) {
            std::cout << std::fixed << std::setprecision(1) << "  " << M.ModeLabel
                      << " (n=" << M.Count << "): med=" << M.MedianErr << "u, p90=" << M.P90Err
                      << "u, max=" << M.MaxErr << "u\n";
        }
        const std::size_t ShowN = std::min<std::size_t>(Report.Replay.TopOutliers.size(), 5u);
        if (ShowN > 0) {
            std::cout << "[Replay Top Outliers]\n";
            for (std::size_t I = 0; I < ShowN; ++I) {
                const auto& O = Report.Replay.TopOutliers[I];
                std::cout << std::fixed << std::setprecision(1) << "  #" << O.Id << " "
                          << O.ModeLabel << " sim=" << O.SimErr << "u (rec=" << O.RecordedErr
                          << "u)" << (O.TimedOut ? " TIMEOUT" : "") << "\n";
            }
        }
    }

    std::filesystem::create_directories(Opt.OutDir);
    if (!Opt.BaselinePath.empty()) {
        Report.Diffs = LoadAndDiffBaseline(Report, Opt.BaselinePath);
        if (!Report.Diffs.empty()) {
            std::cout << "[Baseline Diff]\n";
            for (const auto& D : Report.Diffs) {
                std::cout << std::fixed << std::setprecision(1) << "  [" << D.Verdict << "] "
                          << D.ScenarioName << " | Loss " << D.PrevLoss << "->" << D.CurrLoss
                          << "u | P(hit) " << (D.PrevHitProb * 100.0) << "%->"
                          << (D.CurrHitProb * 100.0) << "%";
                if (!D.Reason.empty()) {
                    std::cout << " (" << D.Reason << ")";
                }
                std::cout << "\n";
            }
        }
    }

    const auto CfgPath = Opt.OutDir / "verify_audit.cfg";
    (void)WriteCs2VerifyCfg(Report, CfgPath);
    if (Opt.SaveBaseline) {
        const auto BaseOut = Opt.BaselinePath.empty() ? (Opt.OutDir / "audit_baseline.json")
                                                      : Opt.BaselinePath;
        (void)SaveBaselineJson(Report, BaseOut);
    }

    std::cout << "Wrote " << CfgPath.string() << "\n";
    const bool Regressed = Opt.FailOnRegression && Report.RegressionCount() > 0;
    return (Report.FailCount() == 0 && !Regressed) ? 0 : 1;
}
