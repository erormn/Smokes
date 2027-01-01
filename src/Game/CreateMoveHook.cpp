#include "Game/CreateMoveHook.hpp"

#include "Game/Offsets.hpp"

namespace Smokes::Game {

bool CreateMoveHook::Install(TrialController* Controller) noexcept {
    s_Controller = Controller;
    s_Instance = this;
    void* Target = FindModulePattern(L"client.dll", PatternTable::kCreateMove);
    if (Target == nullptr) {
        return false;
    }
    return m_Hook.Install(Target, reinterpret_cast<void*>(&CreateMoveHook::Detour));
}

void CreateMoveHook::Uninstall() noexcept {
    m_Hook.Reset();
    s_Controller = nullptr;
    s_Instance = nullptr;
}

bool __fastcall CreateMoveHook::Detour(void* Input, int Slot, bool Active) noexcept {
    using OrigFn = bool(__fastcall*)(void*, int, bool);
    const bool Result = (s_Instance != nullptr && s_Instance->m_Hook.IsActive())
                            ? s_Instance->m_Hook.GetOriginal<OrigFn>()(Input, Slot, Active)
                            : false;

    if (s_Controller != nullptr && s_Controller->IsActive()) {
        InputButtons Buttons{};
        Angle View{};
        s_Controller->OnTick(Buttons, View, 1.0f / 64.0f);
    }
    return Result;
}

} // namespace Smokes::Game
