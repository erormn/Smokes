#include "AuditChecks.hpp"
#include "AuditTypes.hpp"
#include "LandmarkProbe.hpp"
#include "Map/MapGeometry.hpp"
#include "ReplayRunner.hpp"
#include "ReportWriters.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

using Catch::Approx;
using namespace Smokes;
using namespace Smokes::Audit;
using Smokes::Map::MapGeometry;

namespace {

struct SimpleMesh {
    std::vector<Vec3> Verts;
    std::vector<std::uint32_t> Indices;

    void AddQuad(Vec3 A, Vec3 B, Vec3 C, Vec3 D) {
        const auto Base = static_cast<std::uint32_t>(Verts.size());
        Verts.push_back(A);
        Verts.push_back(B);
        Verts.push_back(C);
        Verts.push_back(D);
        Indices.insert(Indices.end(), {Base, Base + 1, Base + 2, Base, Base + 2, Base + 3});
    }

    [[nodiscard]] MapGeometry Build() {
        return MapGeometry::BuildFromTriangles(std::move(Verts), std::move(Indices));
    }
};

} // namespace

TEST_CASE("LandmarkProbe detects empty sky vs nearby wall silhouette edge", "[audit]") {
    SimpleMesh Mesh;
    // Flat floor only
    Mesh.AddQuad({-500.0f, -500.0f, 0.0f}, {500.0f, -500.0f, 0.0f}, {500.0f, 500.0f, 0.0f},
                 {-500.0f, 500.0f, 0.0f});
    const MapGeometry OpenGeo = Mesh.Build();

    const auto SkyRep = ProbeAimLandmark({0.0f, 0.0f, 64.0f}, {-45.0f, 0.0f}, OpenGeo);
    REQUIRE_FALSE(SkyRep.HasLandmark);
    REQUIRE_FALSE(SkyRep.DirectHit);
    REQUIRE(SkyRep.MinLandmarkAngleDeg > 10.0f);
    REQUIRE(SkyRep.EdgeCount == 0);

    // Add a vertical wall at X = 200, Y in [-200..0], Z in [0..200] -> edge at Y = 0 (Yaw = 0)
    Mesh.AddQuad({200.0f, -200.0f, 0.0f}, {200.0f, 0.0f, 0.0f}, {200.0f, 0.0f, 200.0f},
                 {200.0f, -200.0f, 200.0f});
    const MapGeometry WallGeo = Mesh.Build();

    // Aim 1.5 deg into sky next to the wall silhouette edge
    const auto EdgeRep = ProbeAimLandmark({0.0f, 0.0f, 64.0f}, {-10.0f, 1.5f}, WallGeo);
    REQUIRE(EdgeRep.HasLandmark);
    REQUIRE(EdgeRep.EdgeCount > 0);
    REQUIRE(EdgeRep.MinLandmarkAngleDeg <= 2.5f);
}

TEST_CASE("ProbeStandAnchorDist measures nearest wall within 96u", "[audit]") {
    SimpleMesh Mesh;
    Mesh.AddQuad({-500.0f, -500.0f, 0.0f}, {500.0f, -500.0f, 0.0f}, {500.0f, 500.0f, 0.0f},
                 {-500.0f, 500.0f, 0.0f});
    Mesh.AddQuad({30.0f, -100.0f, 0.0f}, {30.0f, 100.0f, 0.0f}, {30.0f, 100.0f, 128.0f},
                 {30.0f, -100.0f, 128.0f});
    const MapGeometry Geo = Mesh.Build();

    REQUIRE(ProbeStandAnchorDist({0.0f, 0.0f, 0.0f}, Geo) == Approx(30.0f).margin(1.0f));
    REQUIRE(ProbeStandAnchorDist({-250.0f, 0.0f, 0.0f}, Geo) > 96.0f);
}

TEST_CASE("AuditChecks: ComputeRobustness, StandVsJump, and CheckRegistry extensibility",
          "[audit]") {
    SimpleMesh Mesh;
    Mesh.AddQuad({-500.0f, -1000.0f, 0.0f}, {2000.0f, -1000.0f, 0.0f}, {2000.0f, 1000.0f, 0.0f},
                 {-500.0f, 1000.0f, 0.0f});
    const MapGeometry Geo = Mesh.Build();

    ThrowSpec StandSpec{};
    StandSpec.Origin = {0.0f, 0.0f, 64.0f};
    StandSpec.ViewAngle = {-20.0f, 0.0f};
    StandSpec.Mode = {ButtonMode::Lmb, MoveMode::Stand};
    const auto StandLand = Optimizer::SimulateSmoke(StandSpec, Geo);
    REQUIRE(StandLand.has_value());

    const auto Rob = ComputeRobustness(StandSpec, *StandLand, Geo, 25.0);
    REQUIRE(Rob.HitProbability >= 0.90);
    REQUIRE(Rob.AimHeatmap[12] <= 1.0); // Center cell (2,2)

    // StandVsJump should warn when Jump winner has a robust Stand alternative
    TrialResult JumpWinner{};
    JumpWinner.Spec = StandSpec;
    JumpWinner.Spec.Mode.Move = MoveMode::Jump;
    JumpWinner.DetonationPos = *StandLand;
    JumpWinner.Loss = 2.0;
    JumpWinner.FlightSeconds = 3.5f;

    TrialResult StandAlt{};
    StandAlt.Spec = StandSpec;
    StandAlt.DetonationPos = *StandLand;
    StandAlt.Loss = 3.0;

    std::vector<TrialResult> Pool = {JumpWinner, StandAlt};
    AuditContext Ctx{};
    Ctx.Item = {"Test", "flat", StandSpec.Origin, *StandLand};
    Ctx.Best = JumpWinner;
    Ctx.AllCandidates = &Pool;
    Ctx.Tracer = &Geo;
    Ctx.Tolerance = 25.0;
    Ctx.Robustness = Rob;

    auto Reg = CreateDefaultCheckRegistry();
    REQUIRE(Reg.Size() == 5);
    const auto Results = Reg.RunAll(Ctx);
    bool FoundStandWarn = false;
    for (const auto& R : Results) {
        if (R.Name == "StandVsJump" && R.Result.Status == CheckStatus::Warn) {
            FoundStandWarn = true;
        }
    }
    REQUIRE(FoundStandWarn);
}

TEST_CASE("ReplayRunner parses valid CSV rows and skips malformed lines safely", "[audit]") {
    const auto TmpCsv = std::filesystem::temp_directory_path() / "smokefish_test_replay.csv";
    {
        std::ofstream Out(TmpCsv);
        Out << "# comment line\n";
        Out << "bad,row,too,short\n";
        Out << "1,UNKNOWN_MODE,0,0,64,-20,0,100,0,0,100,0,0,0\n";
        Out << "2,LMB+Stand,0,0,64,-20,0,nan,0,0,100,0,0,0\n";
        Out << "3,LMB+Stand,0,0,64,-20,0,500,0,2,500,0,2,0.5\n";
    }
    const auto Loaded = LoadGroundTruthCsv(TmpCsv);
    std::filesystem::remove(TmpCsv);

    REQUIRE(Loaded.Rows.size() == 1);
    REQUIRE(Loaded.SkippedRows == 3);
    REQUIRE(Loaded.Rows[0].Id == 3);

    SimpleMesh Mesh;
    Mesh.AddQuad({-500.0f, -500.0f, 0.0f}, {2000.0f, -500.0f, 0.0f}, {2000.0f, 500.0f, 0.0f},
                 {-500.0f, 500.0f, 0.0f});
    const MapGeometry Geo = Mesh.Build();
    const auto Summary = RunGroundTruthReplay(Loaded, Geo);
    REQUIRE(Summary.TotalRows == 1);
    REQUIRE(Summary.PerMode.size() == 1);
    REQUIRE(Summary.TopOutliers.size() == 1);
}

TEST_CASE("ReportWriters escape CFG and round-trip baseline JSON safely", "[audit]") {
    AuditReport Rep{};
    Rep.MapName = "de_dust2";
    ScenarioAudit Sa{};
    Sa.Item.Name = "A <site> & \"mid\"; echo pwn";
    Sa.Found = true;
    Sa.Best.Loss = 5.0;
    Sa.Robustness.HitProbability = 0.92;
    Sa.Cs2Command = "setpos_exact 0 0 0; setang -20 0 0";
    Rep.Scenarios.push_back(Sa);

    const auto Tmp = std::filesystem::temp_directory_path();
    const auto CfgPath = Tmp / "sf_test_verify.cfg";
    const auto BasePath = Tmp / "sf_test_baseline.json";

    REQUIRE(WriteCs2VerifyCfg(Rep, CfgPath));
    REQUIRE(SaveBaselineJson(Rep, BasePath));

    std::string Cfg;
    {
        std::ifstream CIn(CfgPath);
        Cfg.assign((std::istreambuf_iterator<char>(CIn)), {});
    }
    REQUIRE(Cfg.find("bind F8 sf_next") != std::string::npos);
    REQUIRE(Cfg.find("echo pwn") != std::string::npos);
    REQUIRE(Cfg.find("; echo pwn") == std::string::npos);

    const auto Diffs = LoadAndDiffBaseline(Rep, BasePath);
    REQUIRE(Diffs.size() == 1);
    REQUIRE(Diffs[0].Verdict == "UNCHANGED");

    // Regression detection: Stand -> Jump and Landmark -> Sky
    AuditReport RegRep = Rep;
    RegRep.Scenarios[0].Best.Spec.Mode.Move = MoveMode::Stand;
    RegRep.Scenarios[0].Landmark.HasLandmark = true;
    REQUIRE(SaveBaselineJson(RegRep, BasePath));
    RegRep.Scenarios[0].Best.Spec.Mode.Move = MoveMode::Jump;
    RegRep.Scenarios[0].Landmark.HasLandmark = false;
    const auto RegDiffs = LoadAndDiffBaseline(RegRep, BasePath);
    REQUIRE(RegDiffs.size() == 1);
    REQUIRE(RegDiffs[0].Verdict == "REGRESSED");
    REQUIRE(RegDiffs[0].Reason.find("stand->jump") != std::string::npos);
    REQUIRE(RegDiffs[0].Reason.find("landmark->sky") != std::string::npos);

    // Scenario CSV loader
    const auto ScenCsv = Tmp / "sf_test_scenarios.csv";
    {
        std::ofstream SOut(ScenCsv);
        SOut << "# name,map,ex,ey,ez,tx,ty,tz\n";
        SOut << "T-Spawn -> Xbox,de_dust2,-300,-1164,77,-304,1430,-28\n";
        SOut << "bad,row\n";
    }
    const auto LoadedScen = LoadScenariosCsv(ScenCsv);
    REQUIRE(LoadedScen.size() == 1);
    REQUIRE(LoadedScen[0].Name == "T-Spawn -> Xbox");
    std::filesystem::remove(ScenCsv);

    // Missing baseline returns empty cleanly
    REQUIRE(LoadAndDiffBaseline(Rep, Tmp / "nonexistent_sf_baseline.json").empty());

    std::filesystem::remove(CfgPath);
    std::filesystem::remove(BasePath);
}
