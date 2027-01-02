#include "LineupAuditFramework.hpp"
#include "Map/MapGeometry.hpp"
#include "Optimizer/GrenadeSim.hpp"
#include "Optimizer/ParallelSearch.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <vector>

using Smokes::Angle;
using Smokes::ComputeLoss;
using Smokes::MoveMode;
using Smokes::ThrowSpec;
using Smokes::Vec3;
using Smokes::Map::MapGeometry;
using Smokes::Optimizer::ParallelSearchConfig;
using Smokes::Optimizer::RunParallelSearch;
using Smokes::Optimizer::SimulateSmoke;

namespace {

struct MeshBuilder {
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

[[nodiscard]] int CountStableNeighbors(const ThrowSpec& Spec, Vec3 Target,
                                       const Smokes::Optimizer::IWorldTracer& Tracer,
                                       double StabLimit) {
    constexpr float kPitchMin = -85.0f;
    constexpr float kPitchMax = 8.0f;
    const Angle Offs[4] = {{0.2f, 0.0f}, {-0.2f, 0.0f}, {0.0f, 0.2f}, {0.0f, -0.2f}};
    int Stable = 0;
    for (const auto& Off : Offs) {
        ThrowSpec P = Spec;
        P.ViewAngle.Pitch = std::clamp(P.ViewAngle.Pitch + Off.Pitch, kPitchMin, kPitchMax);
        P.ViewAngle.Yaw = Smokes::NormalizeYaw(P.ViewAngle.Yaw + Off.Yaw);
        if (const auto Land = SimulateSmoke(P, Tracer);
            Land.has_value() && ComputeLoss(*Land, Target) <= StabLimit) {
            ++Stable;
        }
    }
    return Stable;
}

} // namespace

TEST_CASE("3-stage solver prefers fast stable Stand throw over high-arc Jump on open courtyard",
          "[solver][benchmark]") {
    MeshBuilder Mesh;
    // Flat floor Z = 0 covering [-500..2000] x [-1000..1000]
    Mesh.AddQuad({-500.0f, -1000.0f, 0.0f}, {2000.0f, -1000.0f, 0.0f}, {2000.0f, 1000.0f, 0.0f},
                 {-500.0f, 1000.0f, 0.0f});
    const MapGeometry Geo = Mesh.Build();

    const Vec3 Origin{0.0f, 0.0f, 64.0f};
    const Vec3 Target{950.0f, 120.0f, 2.0f};

    ParallelSearchConfig Cfg{};
    Cfg.Tolerance = 20.0;
    Cfg.BudgetPerSpot = 320;
    Cfg.SpotRadius = 0.0f;
    Cfg.WorkerCount = 2;
    Cfg.StaticOnly = true;

    const std::atomic<bool> Cancel{false};
    const auto Res = RunParallelSearch(Origin, Target, Geo, Cfg, Cancel);

    REQUIRE_FALSE(Res.TopCandidates.empty());
    const auto& Best = Res.TopCandidates.front();
    REQUIRE_FALSE(Best.TimedOut);
    REQUIRE(Best.Loss <= 12.0);
    REQUIRE(Best.Spec.Mode.Move == MoveMode::Stand);
    REQUIRE(Best.FlightSeconds <= 4.5f);
    REQUIRE(CountStableNeighbors(Best.Spec, Target, Geo, Cfg.Tolerance * 1.5) == 4);
}

TEST_CASE("3-stage solver clears blocking wall and rejects narrow sub-hull slit",
          "[solver][benchmark]") {
    MeshBuilder Mesh;
    // Floor at Z = 0
    Mesh.AddQuad({-400.0f, -800.0f, 0.0f}, {1800.0f, -800.0f, 0.0f}, {1800.0f, 800.0f, 0.0f},
                 {-400.0f, 800.0f, 0.0f});
    // Tall wall at X = 500 from Z = 0..220 with a 3.0u slit around Y = 0 (blocks +-2u hull!)
    Mesh.AddQuad({500.0f, -600.0f, 0.0f}, {500.0f, -1.5f, 0.0f}, {500.0f, -1.5f, 220.0f},
                 {500.0f, -600.0f, 220.0f});
    Mesh.AddQuad({500.0f, 1.5f, 0.0f}, {500.0f, 600.0f, 0.0f}, {500.0f, 600.0f, 220.0f},
                 {500.0f, 1.5f, 220.0f});
    // Backstop wall behind target at X = 1120 so banked rebounds settle cleanly on target
    Mesh.AddQuad({1120.0f, -400.0f, 0.0f}, {1120.0f, 400.0f, 0.0f}, {1120.0f, 400.0f, 350.0f},
                 {1120.0f, -400.0f, 350.0f});

    const MapGeometry Geo = Mesh.Build();

    // Verify the 3.0u slit at (500, 0, 100) blocks a +-2.0u grenade hull trace
    const auto SlitHit = Geo.TraceHull({450.0f, 0.0f, 100.0f}, {550.0f, 0.0f, 100.0f}, 2.0f);
    REQUIRE(SlitHit.Fraction < 1.0f);

    const Vec3 Origin{0.0f, 0.0f, 64.0f};
    const Vec3 Target{1050.0f, 0.0f, 2.0f};

    ParallelSearchConfig Cfg{};
    Cfg.Tolerance = 25.0;
    Cfg.BudgetPerSpot = 320;
    Cfg.SpotRadius = 0.0f;
    Cfg.WorkerCount = 2;
    Cfg.StaticOnly = true;

    const std::atomic<bool> Cancel{false};
    const auto Res = RunParallelSearch(Origin, Target, Geo, Cfg, Cancel);

    REQUIRE_FALSE(Res.TopCandidates.empty());
    const auto& Best = Res.TopCandidates.front();
    REQUIRE_FALSE(Best.TimedOut);
    REQUIRE(Best.Loss <= Cfg.Tolerance);
    REQUIRE(CountStableNeighbors(Best.Spec, Target, Geo, Cfg.Tolerance * 1.5) == 4);
}

TEST_CASE("Dust2 multi-spot 3-stage solver accuracy & stability benchmark",
          "[solver][benchmark][dust2]") {
    const std::filesystem::path MapPath = "d:/Projects/Smokes/maps/de_dust2.s2mg";
    if (!std::filesystem::exists(MapPath)) {
        SUCCEED("de_dust2.s2mg not present; skipping Dust2 benchmark");
        return;
    }

    const auto GeoOpt = MapGeometry::LoadFromFile(MapPath);
    REQUIRE(GeoOpt.has_value());
    const MapGeometry& Geo = *GeoOpt;

    struct TacticalScenario {
        const char* Name;
        Vec3 EyeOrigin;
        Vec3 Target;
    };

    const TacticalScenario Scenarios[] = {
        {"T-Spawn -> Xbox", {-299.97f, -1163.97f, 77.68f}, {-304.31f, 1429.91f, -27.97f}},
        {"T-Spawn -> Long Corner", {-299.97f, -1163.96f, 77.68f}, {708.36f, 563.22f, 0.57f}},
        {"Elevator -> Long Doors", {1004.97f, 2379.97f, 27.47f}, {539.07f, 650.85f, 1.42f}},
    };

    ParallelSearchConfig Cfg{};
    Cfg.Tolerance = 25.0;
    Cfg.BudgetPerSpot = 260;
    Cfg.SpotRadius = 0.0f;
    Cfg.StaticOnly = true;

    const std::atomic<bool> Cancel{false};
    for (const auto& S : Scenarios) {
        CAPTURE(S.Name);
        const auto Res = RunParallelSearch(S.EyeOrigin, S.Target, Geo, Cfg, Cancel);
        REQUIRE_FALSE(Res.TopCandidates.empty());
        const auto& Best = Res.TopCandidates.front();
        REQUIRE_FALSE(Best.TimedOut);
        REQUIRE(Best.Loss <= Cfg.Tolerance);
        REQUIRE(CountStableNeighbors(Best.Spec, S.Target, Geo, Cfg.Tolerance * 1.5) >= 3);
    }
}

TEST_CASE("Lineup quality audit: accuracy + throwability (aim & pos margin) on real maps",
          "[solver][quality]") {
    using namespace Smokes::Testing;

    const std::filesystem::path Dust2Path = "d:/Projects/Smokes/maps/de_dust2.s2mg";
    if (!std::filesystem::exists(Dust2Path)) {
        SUCCEED("de_dust2.s2mg not present; skipping quality audit");
        return;
    }

    const auto GeoOpt = MapGeometry::LoadFromFile(Dust2Path);
    REQUIRE(GeoOpt.has_value());

    const std::vector<LineupScenario> Scenarios = {
        {"Dust2 T-Spawn -> Xbox", "de_dust2", {-299.97f, -1163.97f, 77.68f}, {-304.31f, 1429.91f, -27.97f}},
        {"Dust2 T-Spawn -> Long Corner", "de_dust2", {-299.97f, -1163.96f, 77.68f}, {708.36f, 563.22f, 0.57f}},
        {"Dust2 Elevator -> Long Doors", "de_dust2", {1004.97f, 2379.97f, 27.47f}, {539.07f, 650.85f, 1.42f}},
        {"Dust2 Long A -> A-Ramp", "de_dust2", {953.48f, 1035.20f, 0.21f}, {1146.50f, 2150.62f, 3.57f}},
        {"Dust2 T-Spawn -> Double Doors", "de_dust2", {-420.18f, -840.51f, 93.78f}, {-406.9f, 1633.0f, -126.1f}},
    };

    const std::vector<QualityRule> Rules = {
        MaxLossRule(25.0, RuleSeverity::Error),
        MinAim02Rule(3, RuleSeverity::Error),
        MinPos4Rule(3, RuleSeverity::Error),
        DeterminismRule(RuleSeverity::Error),
        MinAim05Rule(2, RuleSeverity::Warn),
        MaxFlightRule(6.5f, RuleSeverity::Warn),
    };

    ParallelSearchConfig Cfg{};
    Cfg.Tolerance = 25.0;
    Cfg.BudgetPerSpot = 260;
    Cfg.SpotRadius = 150.0f; // Multi-spot search, same as in-game !go
    Cfg.StaticOnly = true;

    const auto Report = RunLineupAudit(*GeoOpt, Scenarios, Rules, Cfg);
    REQUIRE(Report.TotalFailures == 0);
}
