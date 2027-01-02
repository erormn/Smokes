#include "Game/CreateMoveHook.hpp"

#include "Game/Offsets.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <thread>

namespace Smokes::Game {

namespace {
constexpr std::uint64_t kInAttack = 1ULL << 0;
constexpr std::uint64_t kInJump = 1ULL << 1;
constexpr std::uint64_t kInForward = 1ULL << 3;
constexpr std::uint64_t kInAttack2 = 1ULL << 11;
} // namespace

bool CreateMoveHook::Install(TrialController* Controller) noexcept {
    s_Controller.store(Controller, std::memory_order_release);
    s_Instance.store(this, std::memory_order_release);
    s_GetCmdSeqFn = FindModulePattern(L"client.dll", PatternTable::kGetUserCmdSequence);
    s_GetCmdBySeqFn = FindModulePattern(L"client.dll", PatternTable::kGetUserCmdBySeq);
    void* Target = FindModulePattern(L"client.dll", PatternTable::kCreateMove);
    if (Target == nullptr) {
        return false;
    }
    return m_Hook.Install(Target, reinterpret_cast<void*>(&CreateMoveHook::Detour));
}

void CreateMoveHook::Uninstall() noexcept {
    m_Hook.Reset();
    s_Controller.store(nullptr, std::memory_order_release);
    s_Instance.store(nullptr, std::memory_order_release);
    while (s_InFlight.load(std::memory_order_acquire) > 0) {
        std::this_thread::yield();
    }
}

bool __fastcall CreateMoveHook::Detour(void* Input, int Slot, bool Active) noexcept {
    s_InFlight.fetch_add(1, std::memory_order_acq_rel);
    auto* Inst = s_Instance.load(std::memory_order_acquire);
    using OrigFn = bool(__fastcall*)(void*, int, bool);
    const bool Result = (Inst != nullptr && Inst->m_Hook.IsActive())
                            ? Inst->m_Hook.GetOriginal<OrigFn>()(Input, Slot, Active)
                            : false;

    static auto s_LastFrameTime = std::chrono::steady_clock::now();
    const auto Now = std::chrono::steady_clock::now();
    const float RealDt =
        std::clamp(std::chrono::duration<float>(Now - s_LastFrameTime).count(), 0.0f, 0.1f);
    s_LastFrameTime = Now;

    if (auto* Ctrl = s_Controller.load(std::memory_order_acquire);
        Ctrl != nullptr && Ctrl->IsActive()) {
        InputButtons Buttons{};
        Angle View{};
        if (Input != nullptr) {
            const auto* ViewAngles = reinterpret_cast<const float*>(
                static_cast<const std::byte*>(Input) + PatternTable::kInputViewAnglesOffset);
            View.Pitch = ViewAngles[0];
            View.Yaw = ViewAngles[1];
        }
        Ctrl->OnTick(Buttons, View, RealDt);
        if (Input != nullptr && Ctrl->WantsViewOverride()) {
            auto* ViewAngles = reinterpret_cast<float*>(static_cast<std::byte*>(Input) +
                                                        PatternTable::kInputViewAnglesOffset);
            ViewAngles[0] = View.Pitch;
            ViewAngles[1] = View.Yaw;
            ViewAngles[2] = 0.0f;
        }
    }
    s_InFlight.fetch_sub(1, std::memory_order_acq_rel);
    return Result;
}

} // namespace Smokes::Game
