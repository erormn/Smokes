#pragma once

#include "Common/Types.hpp"

#include <array>
#include <string>
#include <vector>

namespace Smokes::Audit {

enum class CheckStatus {
    Pass,
    Warn,
    Fail,
};

struct CheckResult {
    CheckStatus Status = CheckStatus::Pass;
    int Score = 100; // 0..100
    std::string Summary;
    std::string Detail;
};

struct NamedCheckResult {
    std::string Name;
    CheckResult Result;
};

struct Scenario {
    std::string Name;
    std::string MapName;
    Vec3 EyeOrigin{};
    Vec3 Target{};
};

struct GroundTruthRow {
    int Id = 0;
    std::string ModeLabel;
    ThrowMode Mode{};
    Vec3 EyeOrigin{};
    Angle ViewAngle{};
    Vec3 RealLand{};
    Vec3 RecordedSimLand{};
    double RecordedErr = 0.0;
};

struct LandmarkCell {
    bool Hit = false;
    float Distance = 0.0f;
    Vec3 Normal{};
    bool IsEdge = false;
};

struct LandmarkReport {
    static constexpr int kGridSize = 9; // -4..+4 deg, step 1 deg
    std::array<LandmarkCell, kGridSize * kGridSize> Grid{};
    bool DirectHit = false;
    float DirectDist = 0.0f;
    bool HasLandmark = false;
    float MinLandmarkAngleDeg = 999.0f;
    int EdgeCount = 0;
    float StandAnchorDist = 999.0f;
};

struct RobustnessReport {
    static constexpr int kHeatmapSize = 5; // -1.0, -0.5, 0.0, +0.5, +1.0 deg
    static constexpr int kQmcSamples = 64;
    double HitProbability = 0.0; // 0.0..1.0
    double MeanLoss = 0.0;
    double P90Loss = 0.0;
    std::array<double, kHeatmapSize * kHeatmapSize> AimHeatmap{};
};

struct ScenarioAudit {
    Scenario Item;
    bool Found = false;
    TrialResult Best{};
    LandmarkReport Landmark{};
    RobustnessReport Robustness{};
    std::vector<NamedCheckResult> Checks;
    std::string Cs2Command;

    [[nodiscard]] CheckStatus OverallStatus() const noexcept {
        if (!Found) {
            return CheckStatus::Fail;
        }
        CheckStatus Worst = CheckStatus::Pass;
        for (const auto& C : Checks) {
            if (C.Result.Status == CheckStatus::Fail) {
                return CheckStatus::Fail;
            }
            if (C.Result.Status == CheckStatus::Warn) {
                Worst = CheckStatus::Warn;
            }
        }
        return Worst;
    }
};

struct ModeReplayStats {
    std::string ModeLabel;
    int Count = 0;
    double MedianErr = 0.0;
    double P90Err = 0.0;
    double MaxErr = 0.0;
};

struct ReplayOutlier {
    int Id = 0;
    std::string ModeLabel;
    double SimErr = 0.0;
    double RecordedErr = 0.0;
    Vec3 EyeOrigin{};
    Angle ViewAngle{};
    Vec3 RealLand{};
    Vec3 SimLand{};
    bool TimedOut = false;
};

struct ReplaySummary {
    int TotalRows = 0;
    int SkippedRows = 0;
    std::vector<ModeReplayStats> PerMode;
    std::vector<ReplayOutlier> TopOutliers;
};

struct BaselineDiff {
    std::string ScenarioName;
    double PrevLoss = 0.0;
    double CurrLoss = 0.0;
    double PrevHitProb = 0.0;
    double CurrHitProb = 0.0;
    float PrevFlight = 0.0f;
    float CurrFlight = 0.0f;
    std::string PrevMove;
    std::string CurrMove;
    bool PrevLandmark = false;
    bool CurrLandmark = false;
    std::string Verdict; // "IMPROVED", "REGRESSED", "UNCHANGED", "NEW"
    std::string Reason;
};

struct AuditReport {
    std::string MapName;
    float SpotRadius = 150.0f;
    double Tolerance = 25.0;
    std::vector<ScenarioAudit> Scenarios;
    ReplaySummary Replay{};
    std::vector<BaselineDiff> Diffs;

    [[nodiscard]] int FailCount() const noexcept {
        int Count = 0;
        for (const auto& S : Scenarios) {
            if (S.OverallStatus() == CheckStatus::Fail) {
                ++Count;
            }
        }
        return Count;
    }

    [[nodiscard]] int WarnCount() const noexcept {
        int Count = 0;
        for (const auto& S : Scenarios) {
            if (S.OverallStatus() == CheckStatus::Warn) {
                ++Count;
            }
        }
        return Count;
    }

    [[nodiscard]] int RegressionCount() const noexcept {
        int Count = 0;
        for (const auto& D : Diffs) {
            if (D.Verdict == "REGRESSED") {
                ++Count;
            }
        }
        return Count;
    }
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

[[nodiscard]] inline const char* StatusLabel(CheckStatus Status) noexcept {
    switch (Status) {
    case CheckStatus::Pass:
        return "PASS";
    case CheckStatus::Warn:
        return "WARN";
    case CheckStatus::Fail:
        return "FAIL";
    }
    return "?";
}

} // namespace Smokes::Audit
