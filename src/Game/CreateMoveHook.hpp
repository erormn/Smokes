#pragma once

#include "Core/ScopedHook.hpp"
#include "Game/TrialController.hpp"

#include <atomic>

namespace Smokes::Game {

class CreateMoveHook {
public:
    ~CreateMoveHook() noexcept { Uninstall(); }

    [[nodiscard]] bool Install(TrialController* Controller) noexcept;
    void Uninstall() noexcept;

private:
    static bool __fastcall Detour(void* Input, int Slot, bool Active) noexcept;

    Core::ScopedHook m_Hook;
    static inline std::atomic<TrialController*> s_Controller{nullptr};
    static inline std::atomic<CreateMoveHook*> s_Instance{nullptr};
    static inline std::atomic<int> s_InFlight{0};
    static inline void* s_GetCmdSeqFn = nullptr;
    static inline void* s_GetCmdBySeqFn = nullptr;
};

} // namespace Smokes::Game
