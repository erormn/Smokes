#include "Map/MapGeometry.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

int main(int Argc, char** Argv) {
    if (Argc != 3) {
        std::cerr << "Usage: SmokesMapBuilder <input.s2mg_raw> <output.s2mg>\n";
        return 1;
    }

    std::ifstream In(Argv[1], std::ios::binary);
    if (!In) {
        std::cerr << "Failed to open input: " << Argv[1] << "\n";
        return 1;
    }

    uint32_t VertexCount = 0;
    uint32_t IndexCount  = 0;
    In.read(reinterpret_cast<char*>(&VertexCount), sizeof(VertexCount));
    In.read(reinterpret_cast<char*>(&IndexCount), sizeof(IndexCount));
    if (!In || VertexCount == 0 || IndexCount == 0 || (IndexCount % 3u) != 0u) {
        std::cerr << "Invalid raw geometry header\n";
        return 1;
    }

    std::vector<Smokes::Vec3> Vertices(VertexCount);
    std::vector<uint32_t> Indices(IndexCount);
    In.read(
        reinterpret_cast<char*>(Vertices.data()),
        static_cast<std::streamsize>(VertexCount) * static_cast<std::streamsize>(sizeof(Smokes::Vec3)));
    In.read(
        reinterpret_cast<char*>(Indices.data()),
        static_cast<std::streamsize>(IndexCount) * static_cast<std::streamsize>(sizeof(uint32_t)));
    if (!In) {
        std::cerr << "Truncated raw geometry file\n";
        return 1;
    }

    const auto Geo = Smokes::Map::MapGeometry::BuildFromTriangles(
        std::move(Vertices), std::move(Indices));
    if (!Geo.SaveToFile(Argv[2])) {
        std::cerr << "Failed to write output: " << Argv[2] << "\n";
        return 1;
    }

    std::cout << "Built " << Argv[2]
              << " | verts=" << Geo.VertexCount()
              << " tris=" << Geo.TriangleCount()
              << " nodes=" << Geo.NodeCount() << "\n";
    return 0;
}
