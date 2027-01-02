#pragma once

#include "Commands/ChatRouter.hpp"
#include "Game/Offsets.hpp"
#include "Game/TrialController.hpp"

#include <cstdio>
#include <cstring>
#include <optional>
#include <string_view>

namespace Smokes::Game {

struct IGameEvent {
    virtual ~IGameEvent() = default;
    virtual const char* GetName() const = 0;
    virtual int GetID() const = 0;
    virtual bool IsReliable() const = 0;
    virtual bool IsLocal() const = 0;
    virtual bool IsEmpty(const void* KeySymbol = nullptr) const = 0;
    virtual bool GetBool(const std::uint32_t* KeySymbol, bool DefaultVal = false) const = 0;
    virtual int GetInt(const std::uint32_t* KeySymbol, int DefaultVal = 0) const = 0;
    virtual std::uint64_t GetUint64(const std::uint32_t* KeySymbol,
                                    std::uint64_t DefaultVal = 0) const = 0;
    virtual float GetFloat(const std::uint32_t* KeySymbol, float DefaultVal = 0.0f) const = 0;
    virtual const char* GetString(const std::uint32_t* KeySymbol,
                                  const char* DefaultVal = "") const = 0;
};

[[nodiscard]] inline std::uint32_t HashGameEventKey(std::string_view Key) noexcept {
    // Source 2 CUtlStringToken / CGameEventKeySymbol: MurmurHash2 with seed 0x31415926.
    constexpr std::uint32_t kM = 0x5bd1e995u;
    constexpr int kR = 24;
    std::uint32_t Len = static_cast<std::uint32_t>(Key.size());
    std::uint32_t H = 0x31415926u ^ Len;
    const auto* Data = reinterpret_cast<const unsigned char*>(Key.data());
    while (Len >= 4) {
        std::uint32_t K = static_cast<std::uint32_t>(Data[0]) |
                          (static_cast<std::uint32_t>(Data[1]) << 8u) |
                          (static_cast<std::uint32_t>(Data[2]) << 16u) |
                          (static_cast<std::uint32_t>(Data[3]) << 24u);
        K *= kM;
        K ^= K >> kR;
        K *= kM;
        H *= kM;
        H ^= K;
        Data += 4;
        Len -= 4;
    }
    switch (Len) {
    case 3:
        H ^= static_cast<std::uint32_t>(Data[2]) << 16u;
        [[fallthrough]];
    case 2:
        H ^= static_cast<std::uint32_t>(Data[1]) << 8u;
        [[fallthrough]];
    case 1:
        H ^= static_cast<std::uint32_t>(Data[0]);
        H *= kM;
        break;
    default:
        break;
    }
    H ^= H >> 13u;
    H *= kM;
    H ^= H >> 15u;
    return H;
}

struct IGameEventListener2 {
    virtual ~IGameEventListener2() = default;
    virtual void FireGameEvent(IGameEvent* Event) = 0;
};

class SmokeEventListener final : public IGameEventListener2 {
public:
    SmokeEventListener(TrialController* Controller, IGameBridge* Bridge) noexcept
        : m_Controller(Controller), m_Bridge(Bridge) {}

    [[nodiscard]] bool Register(void* GameEventManager) noexcept {
        using AddListenerFn =
            std::int64_t(__fastcall*)(void*, IGameEventListener2*, const char*, unsigned char);
        void* AddFn = FindModulePattern(L"client.dll", PatternTable::kGameEventManagerAddListener);
        if (GameEventManager == nullptr || AddFn == nullptr) {
            return false;
        }
        m_EventManager = GameEventManager;
        auto* AddListener = reinterpret_cast<AddListenerFn>(AddFn);
        const bool OkSmoke = AddListener(m_EventManager, this, "smokegrenade_detonate", 0) != 0;
        const bool OkChat = AddListener(m_EventManager, this, "player_chat", 0) != 0;
        (void)AddListener(m_EventManager, this, "server_spawn", 0);
        m_Registered = OkSmoke || OkChat;
        return m_Registered;
    }

    void Unregister() noexcept {
        if (!m_Registered || m_EventManager == nullptr) {
            return;
        }
        // Source2 IGameEventManager2::RemoveListener is at vtable index 5.
        using RemoveListenerFn = void(__fastcall*)(void*, IGameEventListener2*);
        auto** VTable = *reinterpret_cast<void***>(m_EventManager);
        if (VTable != nullptr && VTable[5] != nullptr) {
            reinterpret_cast<RemoveListenerFn>(VTable[5])(m_EventManager, this);
        }
        m_Registered = false;
        m_EventManager = nullptr;
    }

    void FireGameEvent(IGameEvent* Event) noexcept override {
        if (Event == nullptr || m_Controller == nullptr || m_Bridge == nullptr) {
            return;
        }
        const char* Name = Event->GetName();
        if (Name == nullptr) {
            return;
        }
        if (std::strcmp(Name, "smokegrenade_detonate") == 0) {
            static const std::uint32_t kSymX = HashGameEventKey("x");
            static const std::uint32_t kSymY = HashGameEventKey("y");
            static const std::uint32_t kSymZ = HashGameEventKey("z");
            const float X = Event->GetFloat(&kSymX, 0.0f);
            const float Y = Event->GetFloat(&kSymY, 0.0f);
            const float Z = Event->GetFloat(&kSymZ, 0.0f);
            OnSmokeDetonateEvent(X, Y, Z);
            return;
        }

        if (std::strcmp(Name, "server_spawn") == 0) {
            static const std::uint32_t kSymMap = HashGameEventKey("mapname");
            const char* MapName = Event->GetString(&kSymMap, "");
            if (MapName != nullptr && MapName[0] != '\0') {
                if (m_Bridge->LoadOfflineMap(MapName)) {
                    char Buf[192];
                    std::snprintf(Buf, sizeof(Buf),
                                  " \x01[SmokeFish] Loaded \x04%s\x01 BVH geometry into memory.",
                                  MapName);
                    m_Bridge->PrintHudChatOnly(Buf);
                    m_Bridge->PrintConsoleOnly(std::string("[SmokeFish] Loaded ") + MapName +
                                               " BVH geometry into memory.");
                }
            }
            return;
        }

        if (std::strcmp(Name, "player_chat") == 0) {
            static const std::uint32_t kSymText = HashGameEventKey("text");
            const char* Text = Event->GetString(&kSymText, "");
            if (Text != nullptr && Text[0] != '\0') {
                HandleChatMessage(Text);
            }
        }
    }

    void OnSmokeDetonateEvent(float X, float Y, float Z) noexcept {
        if (m_Controller != nullptr) {
            m_Controller->OnSmokeDetonated(Vec3{X, Y, Z});
        }
    }

    void HandleChatMessage(std::string_view Text) noexcept {
        const auto Parsed = Commands::ParseChatCommand(Text);
        if (!Parsed.Error.empty()) {
            m_Bridge->PrintChat(std::string("[SmokeFish] ") + Parsed.Error);
            return;
        }

        switch (Parsed.Kind) {
        case Commands::CommandKind::SetTargetHere:
        case Commands::CommandKind::SetTargetCrosshair: {
            m_Target = m_Bridge->GetPlayerPos();
            char Buf[128];
            std::snprintf(Buf, sizeof(Buf), "[SmokeFish] Target set to (%.1f, %.1f, %.1f).",
                          m_Target->X, m_Target->Y, m_Target->Z);
            m_Bridge->PrintChat(Buf);
            break;
        }
        case Commands::CommandKind::Pick: {
            m_Controller->ToggleTargetPick(PickKind::Target, [this](Vec3 Pos, float Radius) {
                m_Target = Pos;
                m_TargetRadius = Radius;
                char Buf[128];
                std::snprintf(Buf, sizeof(Buf),
                              "[SmokeFish] Destination set to (%.1f, %.1f, %.1f) [r=%.0fu].", Pos.X,
                              Pos.Y, Pos.Z, static_cast<double>(Radius));
                m_Bridge->PrintChat(Buf);
            });
            break;
        }
        case Commands::CommandKind::PickOrigin: {
            m_Controller->ToggleTargetPick(PickKind::Origin, [this](Vec3 Pos, float Radius) {
                m_OriginOverride = Pos;
                m_OriginRadius = Radius;
                char Buf[128];
                std::snprintf(Buf, sizeof(Buf),
                              "[SmokeFish] Throw zone set to (%.1f, %.1f, %.1f) [r=%.0fu].", Pos.X,
                              Pos.Y, Pos.Z, static_cast<double>(Radius));
                m_Bridge->PrintChat(Buf);
            });
            break;
        }
        case Commands::CommandKind::Search: {
            if (!m_Target.has_value()) {
                m_Bridge->PrintChat(
                    "[SmokeFish] No target set. Press F2 (!pick) or type !target here");
                break;
            }
            const Vec3 Origin =
                m_OriginOverride.has_value() ? *m_OriginOverride : m_Bridge->GetPlayerPos();
            if (Origin.X == 0.0f && Origin.Y == 0.0f && Origin.Z == 0.0f) {
                m_Bridge->PrintChat("[SmokeFish] Refusing !search: player origin read as (0,0,0).");
                break;
            }
            Optimizer::OptimizerConfig Cfg{};
            Cfg.Tolerance = static_cast<double>(m_TargetRadius);
            Cfg.SpotRadius = m_OriginRadius;
            Cfg.Budget =
                (Parsed.Depth <= 10) ? (Parsed.Depth * 150) : (std::min)(Parsed.Depth, 2000);
            if (Parsed.Depth >= 3) {
                Cfg.YawMarginDeg = (Parsed.Depth >= 8) ? 95.0f : (Parsed.Depth >= 5) ? 80.0f : 65.0f;
                Cfg.StaticOnly = false;
            }

            if (m_Bridge->GetWorldTracer() != nullptr) {
                m_Controller->StartSimSearch(Origin, *m_Target, Cfg);
                break;
            }

            m_Controller->StartSearch(Origin, *m_Target, Cfg);
            break;
        }
        case Commands::CommandKind::Stop:
            m_Controller->Stop();
            m_Bridge->PrintChat("[SmokeFish] Search stopped.");
            break;
        case Commands::CommandKind::Demo: {
            const auto Best = m_Controller->GetBestResult();
            if (!Best.has_value() || Best->TimedOut) {
                m_Bridge->PrintChat("[SmokeFish] No valid lineup yet.");
                break;
            }
            m_Controller->StartDemo(Best->Spec);
            if (Best->FlightSeconds > 0.0f) {
                const std::string ModeStr = Commands::FormatThrowMode(Best->Spec.Mode);
                char GoBuf[160];
                std::snprintf(GoBuf, sizeof(GoBuf),
                              " \x01[SmokeFish] Ready: \x04%s\x01 (\x04%.2fs\x01 bloom).",
                              ModeStr.c_str(), static_cast<double>(Best->FlightSeconds));
                m_Bridge->PrintHudChatOnly(GoBuf);
            }
            break;
        }
        case Commands::CommandKind::Next: {
            std::size_t Idx = 0;
            std::size_t Total = 0;
            TrialResult Res{};
            if (!m_Controller->NextLineup(Idx, Total, Res)) {
                m_Bridge->PrintChat("[SmokeFish] No valid lineup yet.");
                break;
            }
            m_Controller->StartDemo(Res.Spec);
            const std::string ModeStr = Commands::FormatThrowMode(Res.Spec.Mode);
            char NextBuf[192];
            std::snprintf(NextBuf, sizeof(NextBuf),
                          " \x01[SmokeFish] Lineup \x04#%zu/%zu\x01: \x04%s\x01 "
                          "(\x04%.1fu\x01 off, \x04%.2fs\x01 bloom).",
                          Idx, Total, ModeStr.c_str(), Res.Loss,
                          static_cast<double>(Res.FlightSeconds));
            m_Bridge->PrintHudChatOnly(NextBuf);
            break;
        }
        case Commands::CommandKind::Status: {
            char Buf[160];
            std::snprintf(Buf, sizeof(Buf), "[SmokeFish] Active=%s | Trials=%d | Target=%s",
                          m_Controller->IsActive() ? "yes" : "no", m_Controller->GetTrialCount(),
                          m_Target.has_value() ? "set" : "none");
            m_Bridge->PrintChat(Buf);
            break;
        }
        case Commands::CommandKind::Help:
            m_Bridge->PrintChat("[SmokeFish] F2=!pick (red dest) | F3=!pick origin (blue throw) | "
                                "!search [ndepth] | !go | !next | !fuzz [1..150] | !stop | END=unload");
            break;
        case Commands::CommandKind::Fuzz: {
            const Vec3 Origin =
                m_OriginOverride.has_value() ? *m_OriginOverride : m_Bridge->GetPlayerPos();
            if (Origin.X == 0.0f && Origin.Y == 0.0f && Origin.Z == 0.0f) {
                m_Bridge->PrintChat("[SmokeFish] Refusing !fuzz: player origin read as (0,0,0).");
                break;
            }
            m_Controller->StartFuzz(Origin, Parsed.FuzzCount, Parsed.FuzzJumpOnly);
            break;
        }
        case Commands::CommandKind::None:
            break;
        }
    }

private:
    TrialController* m_Controller = nullptr;
    IGameBridge* m_Bridge = nullptr;
    void* m_EventManager = nullptr;
    bool m_Registered = false;
    std::optional<Vec3> m_Target{};
    std::optional<Vec3> m_OriginOverride{};
    float m_TargetRadius = 25.0f;
    float m_OriginRadius = 96.0f;
};

} // namespace Smokes::Game
