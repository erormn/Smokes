#pragma once

#include "Core/ScopedHook.hpp"
#include "Game/TrialController.hpp"

namespace Smokes::Game {

class CreateMoveHook {
public:
    [[nodiscard]] bool Install(TrialController* Controller) noexcept;
    void Uninstall() noexcept;

private:
    static bool __fastcall Detour(void* Input, int Slot, bool Active) noexcept;

    Core::ScopedHook m_Hook;
    static inline TrialController* s_Controller = nullptr;
    static inline CreateMoveHook* s_Instance = nullptr;
};

} // namespace Smokes::Game
