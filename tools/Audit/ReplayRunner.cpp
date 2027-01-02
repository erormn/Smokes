#include "ReplayRunner.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <sstream>

namespace Smokes::Audit {
namespace {

[[nodiscard]] bool ParseModeString(const std::string& S, ThrowMode& Out) noexcept {
    if (S == "LMB+Stand") {
        Out = {ButtonMode::Lmb, MoveMode::Stand};
        return true;
    }
    if (S == "RMB+Stand") {
        Out = {ButtonMode::Rmb, MoveMode::Stand};
        return true;
    }
    if (S == "LMB+RMB+Stand") {
        Out = {ButtonMode::LmbRmb, MoveMode::Stand};
        return true;
    }
    if (S == "LMB+Jump") {
        Out = {ButtonMode::Lmb, MoveMode::Jump};
        return true;
    }
    if (S == "RMB+Jump") {
        Out = {ButtonMode::Rmb, MoveMode::Jump};
        return true;
    }
    if (S == "LMB+RMB+Jump") {
        Out = {ButtonMode::LmbRmb, MoveMode::Jump};
        return true;
    }
    return false;
}

[[nodiscard]] bool ParseFloatFinite(const std::string& Tok, float& Out) noexcept {
    try {
        std::size_t Pos = 0;
        const float Val = std::stof(Tok, &Pos);
        if (Pos != Tok.size() || !std::isfinite(Val)) {
            return false;
        }
        Out = Val;
        return true;
    } catch (...) {
        return false;
    }
}

[[nodiscard]] bool ParseDoubleFinite(const std::string& Tok, double& Out) noexcept {
    try {
        std::size_t Pos = 0;
        const double Val = std::stod(Tok, &Pos);
        if (Pos != Tok.size() || !std::isfinite(Val)) {
            return false;
        }
        Out = Val;
        return true;
    } catch (...) {
        return false;
    }
}

[[nodiscard]] std::vector<std::string> SplitCsv(const std::string& Line) {
    std::vector<std::string> Parts;
    std::stringstream Ss(Line);
    std::string Item;
    while (std::getline(Ss, Item, ',')) {
        Parts.push_back(Item);
    }
    return Parts;
}

} // namespace

CsvLoadResult LoadGroundTruthCsv(const std::filesystem::path& CsvPath) {
    CsvLoadResult Res{};
    std::ifstream In(CsvPath);
    if (!In.is_open()) {
        return Res;
    }

    std::string Line;
    while (std::getline(In, Line)) {
        if (!Line.empty() && Line.back() == '\r') {
            Line.pop_back();
        }
        if (Line.empty() || Line[0] == '#') {
            continue;
        }

        const auto Cols = SplitCsv(Line);
        if (Cols.size() < 14) {
            ++Res.SkippedRows;
            continue;
        }

        GroundTruthRow Row{};
        try {
            Row.Id = std::stoi(Cols[0]);
        } catch (...) {
            ++Res.SkippedRows;
            continue;
        }
        Row.ModeLabel = Cols[1];
        if (!ParseModeString(Row.ModeLabel, Row.Mode)) {
            ++Res.SkippedRows;
            continue;
        }

        const bool Ok = ParseFloatFinite(Cols[2], Row.EyeOrigin.X) &&
                        ParseFloatFinite(Cols[3], Row.EyeOrigin.Y) &&
                        ParseFloatFinite(Cols[4], Row.EyeOrigin.Z) &&
                        ParseFloatFinite(Cols[5], Row.ViewAngle.Pitch) &&
                        ParseFloatFinite(Cols[6], Row.ViewAngle.Yaw) &&
                        ParseFloatFinite(Cols[7], Row.RecordedSimLand.X) &&
                        ParseFloatFinite(Cols[8], Row.RecordedSimLand.Y) &&
                        ParseFloatFinite(Cols[9], Row.RecordedSimLand.Z) &&
                        ParseFloatFinite(Cols[10], Row.RealLand.X) &&
                        ParseFloatFinite(Cols[11], Row.RealLand.Y) &&
                        ParseFloatFinite(Cols[12], Row.RealLand.Z) &&
                        ParseDoubleFinite(Cols[13], Row.RecordedErr);
        if (!Ok) {
            ++Res.SkippedRows;
            continue;
        }
        Res.Rows.push_back(std::move(Row));
    }
    return Res;
}

std::vector<Scenario> LoadScenariosCsv(const std::filesystem::path& CsvPath) {
    std::vector<Scenario> Out;
    std::ifstream In(CsvPath);
    if (!In.is_open()) {
        return Out;
    }
    std::string Line;
    while (std::getline(In, Line)) {
        if (!Line.empty() && Line.back() == '\r') {
            Line.pop_back();
        }
        if (Line.empty() || Line[0] == '#') {
            continue;
        }
        const auto Cols = SplitCsv(Line);
        if (Cols.size() < 8) {
            continue;
        }
        Scenario S{};
        S.Name = Cols[0];
        S.MapName = Cols[1];
        const bool Ok = ParseFloatFinite(Cols[2], S.EyeOrigin.X) &&
                        ParseFloatFinite(Cols[3], S.EyeOrigin.Y) &&
                        ParseFloatFinite(Cols[4], S.EyeOrigin.Z) &&
                        ParseFloatFinite(Cols[5], S.Target.X) &&
                        ParseFloatFinite(Cols[6], S.Target.Y) &&
                        ParseFloatFinite(Cols[7], S.Target.Z);
        if (Ok && !S.Name.empty()) {
            Out.push_back(std::move(S));
        }
    }
    return Out;
}

ReplaySummary RunGroundTruthReplay(const CsvLoadResult& Loaded,
                                   const Optimizer::IWorldTracer& Tracer) {
    ReplaySummary Summary{};
    Summary.TotalRows = static_cast<int>(Loaded.Rows.size());
    Summary.SkippedRows = Loaded.SkippedRows;
    if (Loaded.Rows.empty()) {
        return Summary;
    }

    std::map<std::string, std::vector<double>> ByMode;
    std::vector<ReplayOutlier> AllOutliers;
    AllOutliers.reserve(Loaded.Rows.size());

    for (const auto& Row : Loaded.Rows) {
        ThrowSpec Spec{Row.EyeOrigin, Row.ViewAngle, Row.Mode, 0};
        const auto Sim = Optimizer::SimulateSmoke(Spec, Tracer);
        ReplayOutlier O{};
        O.Id = Row.Id;
        O.ModeLabel = Row.ModeLabel;
        O.RecordedErr = Row.RecordedErr;
        O.EyeOrigin = Row.EyeOrigin;
        O.ViewAngle = Row.ViewAngle;
        O.RealLand = Row.RealLand;
        if (Sim.has_value()) {
            O.SimLand = *Sim;
            O.SimErr = ComputeLoss(*Sim, Row.RealLand);
        } else {
            O.TimedOut = true;
            O.SimErr = kTimeoutLoss;
        }
        ByMode[Row.ModeLabel].push_back(O.SimErr);
        AllOutliers.push_back(std::move(O));
    }

    for (auto& [Mode, Errs] : ByMode) {
        std::sort(Errs.begin(), Errs.end());
        ModeReplayStats St{};
        St.ModeLabel = Mode;
        St.Count = static_cast<int>(Errs.size());
        St.MedianErr = Errs[Errs.size() / 2];
        const std::size_t P90 = std::min<std::size_t>(
            Errs.size() - 1, static_cast<std::size_t>(static_cast<double>(Errs.size()) * 0.90));
        St.P90Err = Errs[P90];
        St.MaxErr = Errs.back();
        Summary.PerMode.push_back(std::move(St));
    }

    std::sort(AllOutliers.begin(), AllOutliers.end(),
              [](const ReplayOutlier& A, const ReplayOutlier& B) { return A.SimErr > B.SimErr; });
    const std::size_t Keep = std::min<std::size_t>(AllOutliers.size(), 10u);
    Summary.TopOutliers.assign(AllOutliers.begin(),
                               AllOutliers.begin() + static_cast<std::ptrdiff_t>(Keep));
    return Summary;
}

} // namespace Smokes::Audit
