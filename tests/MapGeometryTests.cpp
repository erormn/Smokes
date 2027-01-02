#include "Map/MapGeometry.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>

using Smokes::Vec3;
using Smokes::Map::MapGeometry;

TEST_CASE("MapGeometry builds BVH, traces floor hit, and round-trips S2MG binary", "[map]") {
    std::vector<Vec3> Verts = {
        {-500.0f, -500.0f, 0.0f},
        {500.0f, -500.0f, 0.0f},
        {500.0f, 500.0f, 0.0f},
        {-500.0f, 500.0f, 0.0f},
    };
    std::vector<uint32_t> Indices = {0, 1, 2, 0, 2, 3};

    const MapGeometry Geo = MapGeometry::BuildFromTriangles(Verts, Indices);
    REQUIRE(Geo.VertexCount() == 4);
    REQUIRE(Geo.TriangleCount() == 2);
    REQUIRE(Geo.NodeCount() >= 1);

    const auto RayHit = Geo.TraceHull({0.0f, 0.0f, 100.0f}, {0.0f, 0.0f, -100.0f}, 0.0f);
    REQUIRE(RayHit.Fraction == Catch::Approx(0.5f).margin(1e-4f));
    REQUIRE(RayHit.EndPos.Z == Catch::Approx(0.0f).margin(1e-3f));

    const auto Hit = Geo.TraceHull({0.0f, 0.0f, 100.0f}, {0.0f, 0.0f, -100.0f}, 2.0f);
    REQUIRE(Hit.Fraction == Catch::Approx(0.49f).margin(1e-4f));
    REQUIRE(Hit.EndPos.Z == Catch::Approx(2.0f).margin(1e-3f));
    REQUIRE(Hit.Normal.Z == Catch::Approx(1.0f).margin(1e-4f));

    const auto Miss = Geo.TraceHull({0.0f, 0.0f, 100.0f}, {0.0f, 0.0f, 200.0f}, 2.0f);
    REQUIRE(Miss.Fraction == Catch::Approx(1.0f));

    const auto TmpPath = std::filesystem::temp_directory_path() / "smokes_test_floor.s2mg";
    REQUIRE(Geo.SaveToFile(TmpPath));

    const auto Loaded = MapGeometry::LoadFromFile(TmpPath);
    std::filesystem::remove(TmpPath);
    REQUIRE(Loaded.has_value());
    REQUIRE(Loaded->TriangleCount() == 2);

    const auto Hit2 = Loaded->TraceHull({50.0f, -50.0f, 100.0f}, {50.0f, -50.0f, -100.0f}, 2.0f);
    REQUIRE(Hit2.Fraction == Catch::Approx(0.49f).margin(1e-4f));
    REQUIRE(Hit2.EndPos.Z == Catch::Approx(2.0f).margin(1e-3f));
}
