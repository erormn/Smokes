#pragma once

#include "Game/TrialController.hpp"
#include "Map/MapGeometry.hpp"

#include <memory>
#include <mutex>
#include <string>
#include <string_view>

namespace Smokes::Game {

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
    void* m_DebugDrawCircleFn = nullptr;
    void* m_DebugDrawLineFn = nullptr;
    mutable std::mutex m_MapMutex;
    std::shared_ptr<const Map::MapGeometry> m_OfflineMap;
    std::string m_LoadedMapName;
    std::uintptr_t m_ClientBase = 0;
    bool m_Initialized = false;
};

} // namespace Smokes::Game
