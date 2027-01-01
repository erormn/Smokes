#pragma once

#include "Common/Types.hpp"
#include "Optimizer/GrenadeSim.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace Smokes::Map {

inline constexpr uint32_t kS2mgMagic = 0x474D3253u; // "S2MG"
inline constexpr uint32_t kS2mgVersion = 1u;

struct S2mgHeader {
    uint32_t Magic = kS2mgMagic;
    uint32_t Version = kS2mgVersion;
    uint32_t VertexCount = 0;
    uint32_t IndexCount = 0;
    uint32_t NodeCount = 0;
    uint32_t Reserved[3] = {0, 0, 0};
};
static_assert(sizeof(S2mgHeader) == 32, "S2mgHeader must be 32 bytes");

struct BvhNode {
    float BoundsMin[3] = {0.0f, 0.0f, 0.0f};
    uint32_t LeftOrFirstTri = 0;
    float BoundsMax[3] = {0.0f, 0.0f, 0.0f};
    uint32_t TriCount = 0;
};
static_assert(sizeof(BvhNode) == 32, "BvhNode must be 32 bytes");

class MapGeometry final : public Optimizer::IWorldTracer {
public:
    MapGeometry() = default;

    [[nodiscard]] static std::optional<MapGeometry> LoadFromFile(const std::filesystem::path& Path);

    [[nodiscard]] bool SaveToFile(const std::filesystem::path& Path) const;

    [[nodiscard]] static MapGeometry BuildFromTriangles(std::vector<Vec3> Vertices,
                                                        std::vector<uint32_t> Indices);

    [[nodiscard]] Optimizer::TraceHit TraceHull(Vec3 Start, Vec3 End,
                                                float HalfExtent) const noexcept override;

    [[nodiscard]] uint32_t VertexCount() const noexcept {
        return static_cast<uint32_t>(m_Vertices.size());
    }
    [[nodiscard]] uint32_t TriangleCount() const noexcept {
        return static_cast<uint32_t>(m_Indices.size() / 3);
    }
    [[nodiscard]] uint32_t NodeCount() const noexcept {
        return static_cast<uint32_t>(m_Nodes.size());
    }

private:
    std::vector<Vec3> m_Vertices;
    std::vector<uint32_t> m_Indices;
    std::vector<BvhNode> m_Nodes;
};

} // namespace Smokes::Map
