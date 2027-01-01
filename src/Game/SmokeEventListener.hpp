#pragma once

#include "Commands/ChatRouter.hpp"
#include "Game/Offsets.hpp"
#include "Game/TrialController.hpp"
#include "Optimizer/GrenadeSim.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string_view>

namespace Smokes::Game {

struct IGameEvent {
    virtual ~IGameEvent() = default;
    virtual const char* GetName() const = 0;
    virtual bool GetBool(const char* KeyName, bool DefaultVal = false) const = 0;
    virtual int GetInt(const char* KeyName, int DefaultVal = 0) const = 0;
    virtual std::uint64_t GetUint64(const char* KeyName, std::uint64_t DefaultVal = 0) const = 0;
    virtual float GetFloat(const char* KeyName, float DefaultVal = 0.0f) const = 0;
    virtual const char* GetString(const char* KeyName, const char* DefaultVal = "") const = 0;
};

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
            const float X = Event->GetFloat("x", 0.0f);
            const float Y = Event->GetFloat("y", 0.0f);
            const float Z = Event->GetFloat("z", 0.0f);
            OnSmokeDetonateEvent(X, Y, Z);
            return;
        }

        if (std::strcmp(Name, "player_chat") == 0) {
            const char* Text = Event->GetString("text", "");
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
            m_Bridge->PrintChat(std::string("[Smokes] ") + Parsed.Error);
            return;
        }

        switch (Parsed.Kind) {
        case Commands::CommandKind::SetTargetHere:
        case Commands::CommandKind::SetTargetCrosshair: {
            m_Target = m_Bridge->GetPlayerPos();
            char Buf[128];
            std::snprintf(Buf, sizeof(Buf), "[Smokes] Target set to (%.1f, %.1f, %.1f).",
                          m_Target->X, m_Target->Y, m_Target->Z);
            m_Bridge->PrintChat(Buf);
            break;
        }
        case Commands::CommandKind::Find: {
            if (!m_Target.has_value()) {
                m_Bridge->PrintChat(
                    "[Smokes] No target set. Stand at destination and type !target here");
                break;
            }
            const Vec3 Origin = m_Bridge->GetPlayerPos();
            if (Origin.X == 0.0f && Origin.Y == 0.0f && Origin.Z == 0.0f) {
                m_Bridge->PrintChat("[Smokes] Refusing !find: player origin read as (0,0,0).");
                break;
            }
            Optimizer::OptimizerConfig Cfg{};
            Cfg.Tolerance = Parsed.Tolerance;
            Cfg.Budget = 600;

            if (const auto* Tracer = m_Bridge->GetWorldTracer(); Tracer != nullptr) {
                const auto T0 = std::chrono::steady_clock::now();
                Optimizer::SmokeOptimizer Opt(Origin, *m_Target, Cfg);
                double BestSeen = kTimeoutLoss;
                int TrialsSinceImprove = 0;
                while (Opt.GetPhase() != Optimizer::SearchPhase::Done) {
                    const auto Spec = Opt.SuggestNext();
                    if (!Spec.has_value()) {
                        break;
                    }
                    const auto Landing = Optimizer::SimulateSmoke(*Spec, *Tracer);
                    const bool TimedOut = !Landing.has_value();
                    const double Loss = TimedOut ? kTimeoutLoss : ComputeLoss(*Landing, *m_Target);
                    Opt.Observe(TrialResult{*Spec, Landing, Loss, TimedOut});
                    if (Loss + 1.0 < BestSeen) {
                        BestSeen = Loss;
                        TrialsSinceImprove = 0;
                    } else {
                        ++TrialsSinceImprove;
                    }
                    if (BestSeen <= Cfg.Tolerance ||
                        (Opt.GetTrialCount() >= 80 && TrialsSinceImprove >= 120)) {
                        break;
                    }
                }
                if (const auto Best = Opt.GetBestResult(); Best.has_value() && !Best->TimedOut) {
                    const TrialResult Refined =
                        Optimizer::RefineLineup(*Best, *m_Target, *Tracer, 32);
                    m_LastSimBest = Refined;
                    const auto Ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                        std::chrono::steady_clock::now() - T0)
                                        .count();

                    // Re-evaluate 4-point +-0.2 deg stability on the refined lineup.
                    int StabPassed = 0;
                    const Angle StabOffs[4] = {
                        {0.2f, 0.0f}, {-0.2f, 0.0f}, {0.0f, 0.2f}, {0.0f, -0.2f}};
                    for (const auto& Off : StabOffs) {
                        ThrowSpec P = Refined.Spec;
                        P.ViewAngle.Pitch =
                            std::clamp(P.ViewAngle.Pitch + Off.Pitch, -89.0f, 10.0f);
                        P.ViewAngle.Yaw = NormalizeYaw(P.ViewAngle.Yaw + Off.Yaw);
                        if (const auto L = Optimizer::SimulateSmoke(P, *Tracer);
                            L.has_value() && ComputeLoss(*L, *m_Target) <= Cfg.Tolerance * 1.5) {
                            ++StabPassed;
                        }
                    }
                    const Optimizer::StabilityReport Stab{StabPassed, 4, StabPassed == 4};

                    char DoneBuf[192];
                    const Vec3 SimLand = Refined.DetonationPos.value_or(Vec3{});
                    std::snprintf(DoneBuf, sizeof(DoneBuf),
                                  "[Smokes] Simulated %d throws + refine in %lld ms! "
                                  "SimLand=(%.1f, %.1f, %.1f)",
                                  Opt.GetTrialCount(), static_cast<long long>(Ms), SimLand.X,
                                  SimLand.Y, SimLand.Z);
                    // Full debug output in devconsole only.
                    m_Bridge->PrintConsoleOnly(DoneBuf);
                    m_Bridge->PrintConsoleOnly(Commands::FormatLineupSummary(Refined, Stab));

                    // Clean, color-coded summary in HUD chat.
                    const std::string ModeStr = Commands::FormatThrowMode(Refined.Spec.Mode);
                    const char* StabColor = Stab.IsStable ? "\x04" : "\x09";
                    const char* StabLabel = Stab.IsStable ? "stable" : "fragile";
                    char HudBuf[256];
                    std::snprintf(
                        HudBuf, sizeof(HudBuf),
                        " \x01[Smokes] Found \x04%s\x01 (\x04%.1fu\x01 off, %s%d/4 %s\x01) in "
                        "\x04%lldms\x01.",
                        ModeStr.c_str(), Refined.Loss, StabColor, Stab.Passed, StabLabel,
                        static_cast<long long>(Ms));
                    m_Bridge->PrintHudChatOnly(HudBuf);
                } else {
                    m_Bridge->PrintChat("[Smokes] No valid smoke found in simulation.");
                }
                break;
            }

            m_Controller->StartSearch(Origin, *m_Target, Cfg);
            break;
        }
        case Commands::CommandKind::Stop:
            m_Controller->Stop();
            m_Bridge->PrintChat("[Smokes] Search stopped.");
            break;
        case Commands::CommandKind::Demo: {
            const auto Best =
                m_LastSimBest.has_value() ? m_LastSimBest : m_Controller->GetBestResult();
            if (!Best.has_value() || Best->TimedOut) {
                m_Bridge->PrintChat("[Smokes] No valid lineup to demo yet.");
                break;
            }
            m_Controller->StartDemo(Best->Spec);
            break;
        }
        case Commands::CommandKind::Status: {
            char Buf[160];
            std::snprintf(Buf, sizeof(Buf), "[Smokes] Active=%s | Trials=%d | Target=%s",
                          m_Controller->IsActive() ? "yes" : "no", m_Controller->GetTrialCount(),
                          m_Target.has_value() ? "set" : "none");
            m_Bridge->PrintChat(Buf);
            break;
        }
        case Commands::CommandKind::Help:
            m_Bridge->PrintChat("[Smokes] !target here | !find [tol] | !demo | !status | !stop | "
                                "!help | END=unload");
            break;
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
    std::optional<TrialResult> m_LastSimBest{};
};

} // namespace Smokes::Game
