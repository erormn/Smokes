#pragma once

#include "Game/TrialController.hpp"
#include "Map/MapGeometry.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

namespace Smokes::Game {

// Source 2 Ray_t (0x30 bytes, verified at client.dll Ray_t::InitHull 0x18036DA70):
//   Type == 0 (RAY_TYPE_LINE):   StartOffset(0x00)={0,0,0}, Radius(0x0C)=0
//   Type == 1 (RAY_TYPE_SPHERE): Center(0x00), Radius(0x0C)
//   Type == 2 (RAY_TYPE_HULL):   Mins(0x00), Maxs(0x0C), Type(0x28)=2
struct alignas(16) Source2Ray {
    Vec3 Mins{};
    Vec3 Maxs{};
    std::uint8_t Pad0[0x10]{};
    std::uint8_t Type = 0;
    std::uint8_t Pad1[7]{};
};

static_assert(offsetof(Source2Ray, Mins) == 0x00);
static_assert(offsetof(Source2Ray, Maxs) == 0x0C);
static_assert(offsetof(Source2Ray, Type) == 0x28);
static_assert(sizeof(Source2Ray) == 0x30);

[[nodiscard]] constexpr Source2Ray BuildSource2Ray(float HalfExtent) noexcept {
    Source2Ray Ray{};
    if (HalfExtent > 0.0f) {
        Ray.Mins = Vec3{-HalfExtent, -HalfExtent, -HalfExtent};
        Ray.Maxs = Vec3{HalfExtent, HalfExtent, HalfExtent};
        Ray.Type = 2; // RAY_TYPE_HULL
    }
    return Ray;
}

class Cs2GameBridge final : public IGameBridge, public Optimizer::IWorldTracer {
public:
    [[nodiscard]] bool Initialize() noexcept;
    void Shutdown() noexcept;

    void ExecuteCommand(std::string_view Cmd) noexcept override;
    void SetTimescale(float Scale) noexcept override;
    void SetMouseButtons(bool LmbDown, bool RmbDown) noexcept override;
    void ZeroVelocity() noexcept override;
    void PrintChat(std::string_view Msg) noexcept override;
    void PrintConsoleOnly(std::string_view Msg) noexcept override;
    void PrintHudChatOnly(std::string_view Msg) noexcept override;
    bool PrintHudChatHtml(std::string_view HtmlMsg) noexcept;
    void PrintConsoleColored(std::uint8_t R, std::uint8_t G, std::uint8_t B,
                             std::string_view Msg) noexcept;
    [[nodiscard]] Vec3 GetPlayerPos() const noexcept override;
    [[nodiscard]] std::optional<Vec3> RaycastTarget() const noexcept override;
    [[nodiscard]] std::optional<Optimizer::TraceHit>
    RaycastFromView(Angle ViewAngles) const noexcept override;
    void DrawCircle(Vec3 Center, float Radius, int R, int G, int B, float Alpha, float Duration,
                    bool NoDepthTest = false) noexcept override;
    void DrawLine(Vec3 Start, Vec3 End, int R, int G, int B, float Duration,
                  bool NoDepthTest = false) noexcept override;
    [[nodiscard]] const Optimizer::IWorldTracer* GetWorldTracer() const noexcept override {
        return (m_TraceManager != nullptr && m_TraceShapeFn != nullptr) ? this : nullptr;
    }
    [[nodiscard]] std::shared_ptr<const Optimizer::IWorldTracer>
    GetOfflineTracer() const noexcept override {
        std::scoped_lock Lock(m_MapMutex);
        return m_OfflineMap;
    }
    [[nodiscard]] std::string GetCurrentMapName() const noexcept override;
    bool LoadOfflineMap(std::string_view MapName) noexcept override;
    [[nodiscard]] std::string GetLoadedMapName() const noexcept {
        std::scoped_lock Lock(m_MapMutex);
        return m_LoadedMapName;
    }
    [[nodiscard]] std::uint32_t GetLoadedMapTriCount() const noexcept {
        std::scoped_lock Lock(m_MapMutex);
        return m_OfflineMap ? m_OfflineMap->TriangleCount() : 0u;
    }
    [[nodiscard]] Optimizer::TraceHit TraceHull(Vec3 Start, Vec3 End,
                                                float HalfExtent) const noexcept override;
    [[nodiscard]] void* GetGameEventManager() const noexcept { return m_GameEventManager; }
    [[nodiscard]] void* GetExecuteClientCmdFn() const noexcept { return m_ExecuteClientCmdFn; }
    [[nodiscard]] bool HasHudChat() const noexcept {
        return m_FindHudElementFn != nullptr && m_HudChatPrintfFn != nullptr;
    }

private:
    void* m_EngineClient = nullptr;
    void* m_GameEventManager = nullptr;
    void* m_ExecuteClientCmdFn = nullptr;
    void* m_GetLocalPawnFn = nullptr;
    void* m_TraceManager = nullptr;
    void* m_TraceShapeFn = nullptr;
    void* m_TraceInitFilterFn = nullptr;
    void* m_Tier0MsgFn = nullptr;
    void* m_Tier0ConColorMsgFn = nullptr;
    void* m_Tier0WarningFn = nullptr;
    void* m_FindHudElementFn = nullptr;
    void* m_HudChatPrintfFn = nullptr;
    void* m_HudChatAppendFn = nullptr;
    void* m_DebugDrawCircleFn = nullptr;
    void* m_DebugDrawLineFn = nullptr;
    mutable std::mutex m_MapMutex;
    std::shared_ptr<const Map::MapGeometry> m_OfflineMap;
    std::string m_LoadedMapName;
    std::uintptr_t m_ClientBase = 0;
    bool m_Initialized = false;
};

} // namespace Smokes::Game
