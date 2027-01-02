#include "Map/MapGeometry.hpp"
#include "Optimizer/GrenadeSim.hpp"
#include "Optimizer/SmokeOptimizer.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <iostream>

using Smokes::Vec3;
using Smokes::Map::MapGeometry;
using Smokes::Optimizer::OptimizerConfig;
using Smokes::Optimizer::SimulateSmoke;
using Smokes::Optimizer::SmokeOptimizer;

TEST_CASE("Dust2 S2MG offline geometry & smoke calibration", "[map][calibration]") {
    const std::filesystem::path MapPath = "d:/Projects/Smokes/maps/de_dust2.s2mg";
    if (!std::filesystem::exists(MapPath)) {
        SUCCEED("de_dust2.s2mg not exported yet; skipping offline calibration test");
        return;
    }

    const auto LoadStart = std::chrono::steady_clock::now();
    const auto GeoOpt = MapGeometry::LoadFromFile(MapPath);
    const auto LoadMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - LoadStart)
                            .count();

    REQUIRE(GeoOpt.has_value());
    const MapGeometry& Geo = *GeoOpt;
    REQUIRE(Geo.TriangleCount() > 100000);

    // Verify floor height at Double Doors (-407, 1633, ~-127)
    const auto DdFloor = Geo.TraceHull({-407.0f, 1633.0f, 0.0f}, {-407.0f, 1633.0f, -300.0f}, 2.0f);
    REQUIRE(DdFloor.Fraction < 1.0f);
    REQUIRE(DdFloor.EndPos.Z == Catch::Approx(-127.0f).margin(5.0f));

    // Verify floor height at T-spawn (-420, -840, ~93)
    const auto TFloor = Geo.TraceHull({-420.0f, -840.0f, 200.0f}, {-420.0f, -840.0f, 0.0f}, 2.0f);
    REQUIRE(TFloor.Fraction < 1.0f);
    REQUIRE(TFloor.EndPos.Z == Catch::Approx(93.0f).margin(10.0f));

    // Check 3 real CS2 Dust2 lineups (start/end from getpos_exact, which is eye-height Z)
    struct RealLineup {
        const char* Name;
        Vec3 EyeStart;
        Smokes::Angle Aim;
        Smokes::MoveMode Move;
        Vec3 ExpectedLand;
    };
    const RealLineup Lineups[] = {
        {"T-Spawn -> Xbox (Jump)",
         {-299.968750f, -1163.968750f, 77.683273f},
         {-12.143991f, 90.101135f},
         Smokes::MoveMode::Jump,
         {-304.313599f, 1429.908203f, -27.968750f}},
        {"T-Spawn -> Long Doors Anti-Molly (Jump)",
         {-299.968750f, -1163.957153f, 77.682747f},
         {1.233176f, 57.401138f},
         Smokes::MoveMode::Jump,
         {708.364624f, 563.221619f, 0.566403f}},
        {"Elevator -> Long Doors (Jump)",
         {1004.971375f, 2379.968750f, 27.468996f},
         {-24.757597f, -102.124916f},
         Smokes::MoveMode::Jump,
         {539.068115f, 650.853088f, 1.418089f}},
    };

    for (const auto& L : Lineups) {
        for (const auto Mode : {Smokes::MoveMode::Stand, Smokes::MoveMode::Jump}) {
            Smokes::ThrowSpec Spec{};
            Spec.Origin = L.EyeStart;
            Spec.ViewAngle = L.Aim;
            Spec.Mode = {Smokes::ButtonMode::Lmb, Mode};
            const auto Sim = SimulateSmoke(Spec, Geo);
            if (Sim.has_value()) {
                const double Err = Smokes::ComputeLoss(*Sim, L.ExpectedLand);
                std::cout << "  [" << L.Name << " | "
                          << (Mode == Smokes::MoveMode::Jump ? "Jump" : "Stand") << "] Sim=("
                          << Sim->X << ", " << Sim->Y << ", " << Sim->Z << ") Exp=("
                          << L.ExpectedLand.X << ", " << L.ExpectedLand.Y << ", "
                          << L.ExpectedLand.Z << ") Err=" << Err << "u\n";
            } else {
                std::cout << "  [" << L.Name << " | "
                          << (Mode == Smokes::MoveMode::Jump ? "Jump" : "Stand") << "] TIMEOUT\n";
            }
        }
    }

    // Run offline SmokeOptimizer: T-spawn -> Double Doors
    const Vec3 Origin{-420.18f, -840.51f, 93.78f};
    const Vec3 Target{-406.9f, 1633.0f, -126.1f};
    OptimizerConfig Cfg{};
    Cfg.Tolerance = 32.0;
    Cfg.Budget = 150;

    SmokeOptimizer Opt(Origin, Target, Cfg);
    const auto SimStart = std::chrono::steady_clock::now();
    int Trials = 0;
    while (auto Spec = Opt.SuggestNext()) {
        ++Trials;
        const auto Land = SimulateSmoke(*Spec, Geo);
        Smokes::TrialResult Res{};
        Res.Spec = *Spec;
        if (Land.has_value()) {
            Res.DetonationPos = *Land;
            Res.Loss = Smokes::ComputeLoss(*Land, Target);
            Res.TimedOut = false;
        } else {
            Res.Loss = Smokes::kTimeoutLoss;
            Res.TimedOut = true;
        }
        Opt.Observe(Res);
    }
    const auto BestOpt = Opt.GetBestResult();
    const auto SimMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - SimStart)
                           .count();

    REQUIRE(BestOpt.has_value());
    REQUIRE(BestOpt->DetonationPos.has_value());
    const Vec3 Land = *BestOpt->DetonationPos;
    std::cout << "[Dust2 S2MG] Load=" << LoadMs << "ms | Trials=" << Trials << " in " << SimMs
              << "ms | BestDist=" << BestOpt->Loss << "u | Pitch=" << BestOpt->Spec.ViewAngle.Pitch
              << " Yaw=" << BestOpt->Spec.ViewAngle.Yaw << " Land=(" << Land.X << ", " << Land.Y
              << ", " << Land.Z << ")\n";

    // Real CS2 standing-throw regression assertions (recorded via !go [Debug] telemetry).
    struct StandCase {
        const char* Name;
        Vec3 Origin;
        Smokes::Angle Aim;
        Smokes::ButtonMode Btn;
        Vec3 RealLand;
        double MaxErr;
    };
    const StandCase StandCases[] = {
        {"Long A -> A-Ramp (LMB+Stand, -54.54)",
         {953.48f, 1035.20f, 0.21f},
         {-54.540f, 83.407f},
         Smokes::ButtonMode::Lmb,
         {1146.50f, 2150.62f, 3.57f},
         20.0},
        {"T-Spawn -> B-Tun (LMB+Stand, -54.20)",
         {-978.72f, -849.71f, 116.60f},
         {-54.200f, 152.724f},
         Smokes::ButtonMode::Lmb,
         {-2176.38f, -277.41f, 128.04f},
         45.0},
        {"Short LMB+RMB+Stand (+3.68)",
         {467.69f, 1479.17f, 0.62f},
         {3.680f, -173.931f},
         Smokes::ButtonMode::LmbRmb,
         {-22.29f, 1427.53f, 1.08f},
         25.0},
    };
    for (const auto& C : StandCases) {
        Smokes::ThrowSpec Spec{C.Origin, C.Aim, {C.Btn, Smokes::MoveMode::Stand}, 0};
        const auto Sim = SimulateSmoke(Spec, Geo);
        INFO(C.Name);
        REQUIRE(Sim.has_value());
        const double Err = Smokes::ComputeLoss(*Sim, C.RealLand);
        INFO("SimErr=" << Err << "u");
        REQUIRE(Err <= C.MaxErr);
    }
}
