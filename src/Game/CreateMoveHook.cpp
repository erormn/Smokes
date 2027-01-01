#include "Game/CreateMoveHook.hpp"

#include "Game/Offsets.hpp"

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

    if (auto* Ctrl = s_Controller.load(std::memory_order_acquire);
        Ctrl != nullptr && Ctrl->IsActive()) {
        InputButtons Buttons{};
        Angle View{};
        Ctrl->OnTick(Buttons, View, 1.0f / 64.0f);
        if (Input != nullptr) {
            auto* ViewAngles = reinterpret_cast<float*>(
                static_cast<std::byte*>(Input) + PatternTable::kInputViewAnglesOffset);
            ViewAngles[0] = View.Pitch;
            ViewAngles[1] = View.Yaw;
            ViewAngles[2] = 0.0f;

            if (s_GetCmdSeqFn != nullptr && s_GetCmdBySeqFn != nullptr) {
                using GetSeqFn = std::uint32_t(__fastcall*)(void*);
                using GetCmdFn = void*(__fastcall*)(void*, std::uint32_t);
                const std::uint32_t Seq = reinterpret_cast<GetSeqFn>(s_GetCmdSeqFn)(Input);
                if (void* Cmd = reinterpret_cast<GetCmdFn>(s_GetCmdBySeqFn)(Input, Seq);
                    Cmd != nullptr) {
                    auto* ButtonVal = reinterpret_cast<std::uint64_t*>(
                        static_cast<std::byte*>(Cmd) + PatternTable::kUserCmdButtonsValueOffset);
                    std::uint64_t Mask = 0;
                    if (Buttons.Attack) {
                        Mask |= kInAttack;
                    }
                    if (Buttons.Attack2) {
                        Mask |= kInAttack2;
                    }
                    if (Buttons.Jump) {
                        Mask |= kInJump;
                    }
                    if (Buttons.Forward) {
                        Mask |= kInForward;
                    }
                    *ButtonVal = Mask;
                }
            }
        }
    }
    s_InFlight.fetch_sub(1, std::memory_order_acq_rel);
    return Result;
}

} // namespace Smokes::Game
