#include "Map/MapGeometry.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <limits>
#include <numeric>

namespace Smokes::Map {
namespace {

constexpr uint32_t kMaxLeafTris = 4;
constexpr float kEps = 1e-6f;

struct Aabb {
    Vec3 Min{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
             std::numeric_limits<float>::max()};
    Vec3 Max{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(),
             std::numeric_limits<float>::lowest()};

    void Expand(Vec3 P) noexcept {
        Min.X = std::min(Min.X, P.X);
        Min.Y = std::min(Min.Y, P.Y);
        Min.Z = std::min(Min.Z, P.Z);
        Max.X = std::max(Max.X, P.X);
        Max.Y = std::max(Max.Y, P.Y);
        Max.Z = std::max(Max.Z, P.Z);
    }
};

[[nodiscard]] Vec3 Sub(Vec3 A, Vec3 B) noexcept {
    return {A.X - B.X, A.Y - B.Y, A.Z - B.Z};
}

[[nodiscard]] Vec3 Add(Vec3 A, Vec3 B) noexcept {
    return {A.X + B.X, A.Y + B.Y, A.Z + B.Z};
}

[[nodiscard]] Vec3 Scale(Vec3 V, float S) noexcept {
    return {V.X * S, V.Y * S, V.Z * S};
}

[[nodiscard]] float Dot(Vec3 A, Vec3 B) noexcept {
    return A.X * B.X + A.Y * B.Y + A.Z * B.Z;
}

[[nodiscard]] Vec3 Cross(Vec3 A, Vec3 B) noexcept {
    return {A.Y * B.Z - A.Z * B.Y, A.Z * B.X - A.X * B.Z, A.X * B.Y - A.Y * B.X};
}

[[nodiscard]] Vec3 Normalize(Vec3 V) noexcept {
    const float LenSq = Dot(V, V);
    if (LenSq <= 1e-12f) {
        return {0.0f, 0.0f, 1.0f};
    }
    const float Inv = 1.0f / std::sqrt(LenSq);
    return {V.X * Inv, V.Y * Inv, V.Z * Inv};
}

[[nodiscard]] inline bool IntersectAabb(const BvhNode& Node, Vec3 Origin, Vec3 InvDir,
                                        uint32_t SignMask, float TMax, float Pad,
                                        float& OutTMin) noexcept {
    const float MinX = Node.BoundsMin[0] - Pad;
    const float MaxX = Node.BoundsMax[0] + Pad;
    const bool NegX = (SignMask & 1u) != 0u;
    float TMin = ((NegX ? MaxX : MinX) - Origin.X) * InvDir.X;
    float TFar = ((NegX ? MinX : MaxX) - Origin.X) * InvDir.X;

    const float MinY = Node.BoundsMin[1] - Pad;
    const float MaxY = Node.BoundsMax[1] + Pad;
    const bool NegY = ((SignMask >> 1u) & 1u) != 0u;
    const float TyMin = ((NegY ? MaxY : MinY) - Origin.Y) * InvDir.Y;
    const float TyMax = ((NegY ? MinY : MaxY) - Origin.Y) * InvDir.Y;
    TMin = std::max(TMin, TyMin);
    TFar = std::min(TFar, TyMax);

    const float MinZ = Node.BoundsMin[2] - Pad;
    const float MaxZ = Node.BoundsMax[2] + Pad;
    const bool NegZ = ((SignMask >> 2u) & 1u) != 0u;
    const float TzMin = ((NegZ ? MaxZ : MinZ) - Origin.Z) * InvDir.Z;
    const float TzMax = ((NegZ ? MinZ : MaxZ) - Origin.Z) * InvDir.Z;
    TMin = std::max(TMin, TzMin);
    TFar = std::min(TFar, TzMax);

    OutTMin = TMin;
    return TFar >= std::max(0.0f, TMin) && TMin <= TMax;
}

[[nodiscard]] bool PointInTriangle(Vec3 P, Vec3 V0, Vec3 V1, Vec3 V2, Vec3 N) noexcept {
    const Vec3 C0 = Cross(Sub(V1, V0), Sub(P, V0));
    if (Dot(N, C0) < -1e-4f) {
        return false;
    }
    const Vec3 C1 = Cross(Sub(V2, V1), Sub(P, V1));
    if (Dot(N, C1) < -1e-4f) {
        return false;
    }
    const Vec3 C2 = Cross(Sub(V0, V2), Sub(P, V2));
    return Dot(N, C2) >= -1e-4f;
}

[[nodiscard]] bool SweepSphereTriangle(Vec3 Origin, Vec3 Dir, float Radius, Vec3 V0, Vec3 V1,
                                       Vec3 V2, float BestT, float& OutT,
                                       Vec3& OutNormal) noexcept {
    const Vec3 E1 = Sub(V1, V0);
    const Vec3 E2 = Sub(V2, V0);
    const Vec3 RawN = Cross(E1, E2);
    const float NLenSq = Dot(RawN, RawN);
    if (NLenSq <= 1e-12f) {
        return false;
    }
    const float InvNLen = 1.0f / std::sqrt(NLenSq);
    Vec3 N = Scale(RawN, InvNLen);

    float SignedDist0 = Dot(Sub(Origin, V0), N);
    if (SignedDist0 < 0.0f) {
        N = {-N.X, -N.Y, -N.Z};
        SignedDist0 = -SignedDist0;
    }
    const float NdotD = Dot(Dir, N);

    // Quick plane-slab rejection: if starting above R and moving away/parallel, cannot hit.
    if (SignedDist0 > Radius) {
        if (NdotD >= -1e-7f) {
            return false;
        }
        const float T0 = (Radius - SignedDist0) / NdotD;
        if (T0 > BestT) {
            return false;
        }
        const Vec3 Contact = Sub(Add(Origin, Scale(Dir, T0)), Scale(N, Radius));
        if (PointInTriangle(Contact, V0, V1, V2, N)) {
            OutT = T0;
            OutNormal = N;
            return true;
        }
    }

    // Sphere misses triangle interior on plane contact (or starts within R of plane):
    // test swept sphere against the 3 vertices and 3 edges.
    float LocalBestT = BestT;
    Vec3 LocalBestDelta{};
    bool Hit = false;

    const float DirLenSq = Dot(Dir, Dir);
    const float RadiusSq = Radius * Radius;
    if (DirLenSq <= 1e-12f) {
        return false;
    }

    const Vec3 Verts[3] = {V0, V1, V2};
    for (int I = 0; I < 3; ++I) {
        const Vec3 Oc = Sub(Origin, Verts[I]);
        const float B = Dot(Dir, Oc);
        if (B >= 0.0f) {
            continue;
        }
        const float C = Dot(Oc, Oc) - RadiusSq;
        const float Disc = B * B - DirLenSq * C;
        if (Disc < 0.0f) {
            continue;
        }
        const float T = (-B - std::sqrt(Disc)) / DirLenSq;
        if (T >= 0.0f && T < LocalBestT) {
            LocalBestT = T;
            LocalBestDelta = Sub(Add(Origin, Scale(Dir, T)), Verts[I]);
            Hit = true;
        }
    }

    for (int I = 0; I < 3; ++I) {
        const Vec3 A = Verts[I];
        const Vec3 Bpt = Verts[(I + 1) % 3];
        const Vec3 Edge = Sub(Bpt, A);
        const float EdgeLenSq = Dot(Edge, Edge);
        if (EdgeLenSq <= 1e-12f) {
            continue;
        }
        const float InvEdgeLenSq = 1.0f / EdgeLenSq;
        const Vec3 DirPerp = Sub(Dir, Scale(Edge, Dot(Dir, Edge) * InvEdgeLenSq));
        const Vec3 Oc = Sub(Origin, A);
        const Vec3 OcPerp = Sub(Oc, Scale(Edge, Dot(Oc, Edge) * InvEdgeLenSq));

        const float QA = Dot(DirPerp, DirPerp);
        const float QB = Dot(DirPerp, OcPerp);
        if (QA <= 1e-12f || QB >= 0.0f) {
            continue;
        }
        const float QC = Dot(OcPerp, OcPerp) - RadiusSq;
        const float Disc = QB * QB - QA * QC;
        if (Disc < 0.0f) {
            continue;
        }
        const float T = (-QB - std::sqrt(Disc)) / QA;
        if (T >= 0.0f && T < LocalBestT) {
            const Vec3 HitCenter = Add(Origin, Scale(Dir, T));
            const float S = Dot(Sub(HitCenter, A), Edge) * InvEdgeLenSq;
            if (S > 0.0f && S < 1.0f) {
                const Vec3 Closest = Add(A, Scale(Edge, S));
                LocalBestT = T;
                LocalBestDelta = Sub(HitCenter, Closest);
                Hit = true;
            }
        }
    }

    if (Hit) {
        OutT = LocalBestT;
        OutNormal = Normalize(LocalBestDelta);
        return true;
    }
    return false;
}

[[nodiscard]] bool IntersectTriangle(Vec3 Origin, Vec3 Dir, Vec3 V0, Vec3 V1, Vec3 V2, float BestT,
                                     float& OutT, Vec3& OutNormal) noexcept {
    const Vec3 E1 = Sub(V1, V0);
    const Vec3 E2 = Sub(V2, V0);
    const Vec3 P = Cross(Dir, E2);
    const float Det = Dot(E1, P);
    if (std::fabs(Det) < kEps) {
        return false;
    }

    const float InvDet = 1.0f / Det;
    const Vec3 Tvec = Sub(Origin, V0);
    const float U = Dot(Tvec, P) * InvDet;
    if (U < 0.0f || U > 1.0f) {
        return false;
    }

    const Vec3 Q = Cross(Tvec, E1);
    const float V = Dot(Dir, Q) * InvDet;
    if (V < 0.0f || U + V > 1.0f) {
        return false;
    }

    const float T = Dot(E2, Q) * InvDet;
    if (T < 0.0f || T > BestT) {
        return false;
    }

    OutT = T;
    Vec3 N = Normalize(Cross(E1, E2));
    if (Dot(N, Dir) > 0.0f) {
        N = {-N.X, -N.Y, -N.Z};
    }
    OutNormal = N;
    return true;
}

void BuildNodeRecursive(uint32_t NodeIdx, uint32_t FirstTri, uint32_t TriCount,
                        const std::vector<Vec3>& Vertices, std::vector<uint32_t>& TriOrder,
                        const std::vector<uint32_t>& RawIndices, const std::vector<Vec3>& Centroids,
                        std::vector<BvhNode>& Nodes) {
    Aabb Bounds{};
    Aabb CentroidBounds{};
    for (uint32_t i = 0; i < TriCount; ++i) {
        const uint32_t Tri = TriOrder[FirstTri + i];
        Bounds.Expand(Vertices[RawIndices[Tri * 3 + 0]]);
        Bounds.Expand(Vertices[RawIndices[Tri * 3 + 1]]);
        Bounds.Expand(Vertices[RawIndices[Tri * 3 + 2]]);
        CentroidBounds.Expand(Centroids[Tri]);
    }

    Nodes[NodeIdx].BoundsMin[0] = Bounds.Min.X;
    Nodes[NodeIdx].BoundsMin[1] = Bounds.Min.Y;
    Nodes[NodeIdx].BoundsMin[2] = Bounds.Min.Z;
    Nodes[NodeIdx].BoundsMax[0] = Bounds.Max.X;
    Nodes[NodeIdx].BoundsMax[1] = Bounds.Max.Y;
    Nodes[NodeIdx].BoundsMax[2] = Bounds.Max.Z;

    if (TriCount <= kMaxLeafTris) {
        Nodes[NodeIdx].LeftOrFirstTri = FirstTri;
        Nodes[NodeIdx].TriCount = TriCount;
        return;
    }

    const Vec3 Extent = Sub(CentroidBounds.Max, CentroidBounds.Min);
    int Axis = 0;
    if (Extent.Y > Extent.X) {
        Axis = 1;
    }
    if (Extent.Z > (Axis == 0 ? Extent.X : Extent.Y)) {
        Axis = 2;
    }

    const float AxisExtent = (Axis == 0) ? Extent.X : (Axis == 1 ? Extent.Y : Extent.Z);
    if (AxisExtent <= kEps) {
        Nodes[NodeIdx].LeftOrFirstTri = FirstTri;
        Nodes[NodeIdx].TriCount = TriCount;
        return;
    }

    const uint32_t Mid = FirstTri + TriCount / 2;
    std::nth_element(TriOrder.begin() + FirstTri, TriOrder.begin() + Mid,
                     TriOrder.begin() + FirstTri + TriCount, [&](uint32_t A, uint32_t B) {
                         const Vec3& Ca = Centroids[A];
                         const Vec3& Cb = Centroids[B];
                         if (Axis == 0)
                             return Ca.X < Cb.X;
                         if (Axis == 1)
                             return Ca.Y < Cb.Y;
                         return Ca.Z < Cb.Z;
                     });

    const uint32_t LeftChild = static_cast<uint32_t>(Nodes.size());
    const uint32_t RightChild = LeftChild + 1;
    Nodes.emplace_back();
    Nodes.emplace_back();

    Nodes[NodeIdx].LeftOrFirstTri = LeftChild;
    Nodes[NodeIdx].TriCount = 0;

    BuildNodeRecursive(LeftChild, FirstTri, Mid - FirstTri, Vertices, TriOrder, RawIndices,
                       Centroids, Nodes);
    BuildNodeRecursive(RightChild, Mid, FirstTri + TriCount - Mid, Vertices, TriOrder, RawIndices,
                       Centroids, Nodes);
}

} // namespace

MapGeometry MapGeometry::BuildFromTriangles(std::vector<Vec3> Vertices,
                                            std::vector<uint32_t> Indices) {
    MapGeometry Geo;
    Geo.m_Vertices = std::move(Vertices);

    const uint32_t TriCount = static_cast<uint32_t>(Indices.size() / 3);
    if (TriCount == 0 || Geo.m_Vertices.empty()) {
        return Geo;
    }

    std::vector<Vec3> Centroids(TriCount);
    for (uint32_t i = 0; i < TriCount; ++i) {
        const Vec3& V0 = Geo.m_Vertices[Indices[i * 3 + 0]];
        const Vec3& V1 = Geo.m_Vertices[Indices[i * 3 + 1]];
        const Vec3& V2 = Geo.m_Vertices[Indices[i * 3 + 2]];
        Centroids[i] = {(V0.X + V1.X + V2.X) / 3.0f, (V0.Y + V1.Y + V2.Y) / 3.0f,
                        (V0.Z + V1.Z + V2.Z) / 3.0f};
    }

    std::vector<uint32_t> TriOrder(TriCount);
    std::iota(TriOrder.begin(), TriOrder.end(), 0u);

    Geo.m_Nodes.reserve(TriCount * 2);
    Geo.m_Nodes.emplace_back();
    BuildNodeRecursive(0, 0, TriCount, Geo.m_Vertices, TriOrder, Indices, Centroids, Geo.m_Nodes);

    Geo.m_Indices.resize(static_cast<size_t>(TriCount) * 3);
    for (uint32_t i = 0; i < TriCount; ++i) {
        const uint32_t Src = TriOrder[i];
        Geo.m_Indices[i * 3 + 0] = Indices[Src * 3 + 0];
        Geo.m_Indices[i * 3 + 1] = Indices[Src * 3 + 1];
        Geo.m_Indices[i * 3 + 2] = Indices[Src * 3 + 2];
    }

    return Geo;
}

std::optional<MapGeometry> MapGeometry::LoadFromFile(const std::filesystem::path& Path) {
    std::ifstream In(Path, std::ios::binary);
    if (!In) {
        return std::nullopt;
    }

    S2mgHeader Header{};
    In.read(reinterpret_cast<char*>(&Header), sizeof(Header));
    if (!In || Header.Magic != kS2mgMagic || Header.Version != kS2mgVersion) {
        return std::nullopt;
    }
    if ((Header.IndexCount % 3u) != 0u) {
        return std::nullopt;
    }

    MapGeometry Geo;
    Geo.m_Vertices.resize(Header.VertexCount);
    Geo.m_Indices.resize(Header.IndexCount);
    Geo.m_Nodes.resize(Header.NodeCount);

    if (Header.VertexCount > 0) {
        In.read(reinterpret_cast<char*>(Geo.m_Vertices.data()),
                static_cast<std::streamsize>(Header.VertexCount) *
                    static_cast<std::streamsize>(sizeof(Vec3)));
    }
    if (Header.IndexCount > 0) {
        In.read(reinterpret_cast<char*>(Geo.m_Indices.data()),
                static_cast<std::streamsize>(Header.IndexCount) *
                    static_cast<std::streamsize>(sizeof(uint32_t)));
    }
    if (Header.NodeCount > 0) {
        In.read(reinterpret_cast<char*>(Geo.m_Nodes.data()),
                static_cast<std::streamsize>(Header.NodeCount) *
                    static_cast<std::streamsize>(sizeof(BvhNode)));
    }

    if (!In) {
        return std::nullopt;
    }
    return Geo;
}

bool MapGeometry::SaveToFile(const std::filesystem::path& Path) const {
    std::ofstream Out(Path, std::ios::binary | std::ios::trunc);
    if (!Out) {
        return false;
    }

    S2mgHeader Header{};
    Header.VertexCount = VertexCount();
    Header.IndexCount = static_cast<uint32_t>(m_Indices.size());
    Header.NodeCount = NodeCount();

    Out.write(reinterpret_cast<const char*>(&Header), sizeof(Header));
    if (!m_Vertices.empty()) {
        Out.write(reinterpret_cast<const char*>(m_Vertices.data()),
                  static_cast<std::streamsize>(m_Vertices.size() * sizeof(Vec3)));
    }
    if (!m_Indices.empty()) {
        Out.write(reinterpret_cast<const char*>(m_Indices.data()),
                  static_cast<std::streamsize>(m_Indices.size() * sizeof(uint32_t)));
    }
    if (!m_Nodes.empty()) {
        Out.write(reinterpret_cast<const char*>(m_Nodes.data()),
                  static_cast<std::streamsize>(m_Nodes.size() * sizeof(BvhNode)));
    }

    return static_cast<bool>(Out);
}

Optimizer::TraceHit MapGeometry::TraceHull(Vec3 Start, Vec3 End, float HalfExtent) const noexcept {
    Optimizer::TraceHit Result{};
    Result.EndPos = End;
    Result.Normal = {0.0f, 0.0f, 1.0f};
    Result.Fraction = 1.0f;

    if (m_Nodes.empty()) {
        return Result;
    }

    const Vec3 Dir = Sub(End, Start);
    const float SafeInvX = (std::fabs(Dir.X) > 1e-12f) ? (1.0f / Dir.X) : 1e30f;
    const float SafeInvY = (std::fabs(Dir.Y) > 1e-12f) ? (1.0f / Dir.Y) : 1e30f;
    const float SafeInvZ = (std::fabs(Dir.Z) > 1e-12f) ? (1.0f / Dir.Z) : 1e30f;
    const Vec3 InvDir{SafeInvX, SafeInvY, SafeInvZ};
    const uint32_t SignMask = (SafeInvX < 0.0f ? 1u : 0u) | (SafeInvY < 0.0f ? 2u : 0u) |
                              (SafeInvZ < 0.0f ? 4u : 0u);
    const bool UseSphere = (HalfExtent > 0.01f);
    const float Pad = UseSphere ? HalfExtent : 0.0f;

    float BestT = 1.0f;
    Vec3 BestNorm = {0.0f, 0.0f, 1.0f};
    bool HitAny = false;

    float RootTMin = 0.0f;
    if (!IntersectAabb(m_Nodes[0], Start, InvDir, SignMask, BestT, Pad, RootTMin)) {
        return Result;
    }

    std::array<uint32_t, 64> Stack{};
    int StackTop = 0;
    Stack[StackTop++] = 0;

    while (StackTop > 0) {
        const uint32_t NodeIdx = Stack[--StackTop];
        const BvhNode& Node = m_Nodes[NodeIdx];

        if (Node.TriCount > 0) {
            for (uint32_t i = 0; i < Node.TriCount; ++i) {
                const uint32_t Base = (Node.LeftOrFirstTri + i) * 3u;
                const Vec3& V0 = m_Vertices[m_Indices[Base + 0]];
                const Vec3& V1 = m_Vertices[m_Indices[Base + 1]];
                const Vec3& V2 = m_Vertices[m_Indices[Base + 2]];

                float T = 0.0f;
                Vec3 N{};
                const bool Hit =
                    UseSphere ? SweepSphereTriangle(Start, Dir, HalfExtent, V0, V1, V2, BestT, T, N)
                              : IntersectTriangle(Start, Dir, V0, V1, V2, BestT, T, N);
                if (Hit) {
                    BestT = T;
                    BestNorm = N;
                    HitAny = true;
                }
            }
        } else {
            const uint32_t LeftIdx = Node.LeftOrFirstTri;
            const uint32_t RightIdx = LeftIdx + 1u;
            float LeftT = 0.0f;
            float RightT = 0.0f;
            const bool HitL =
                IntersectAabb(m_Nodes[LeftIdx], Start, InvDir, SignMask, BestT, Pad, LeftT);
            const bool HitR =
                IntersectAabb(m_Nodes[RightIdx], Start, InvDir, SignMask, BestT, Pad, RightT);

            if (HitL && HitR) {
                if (StackTop + 2 <= static_cast<int>(Stack.size())) {
                    // Push farther child first so nearer child is popped first (front-to-back).
                    if (LeftT <= RightT) {
                        Stack[StackTop++] = RightIdx;
                        Stack[StackTop++] = LeftIdx;
                    } else {
                        Stack[StackTop++] = LeftIdx;
                        Stack[StackTop++] = RightIdx;
                    }
                }
            } else if (HitL) {
                if (StackTop < static_cast<int>(Stack.size())) {
                    Stack[StackTop++] = LeftIdx;
                }
            } else if (HitR) {
                if (StackTop < static_cast<int>(Stack.size())) {
                    Stack[StackTop++] = RightIdx;
                }
            }
        }
    }

    if (HitAny) {
        Result.Fraction = BestT;
        Result.EndPos = Add(Start, Scale(Dir, BestT));
        Result.Normal = BestNorm;
    }
    return Result;
}

} // namespace Smokes::Map
