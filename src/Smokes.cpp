#include "Smokes.hpp"

#include "Core/SafetyGate.hpp"
#include "Game/CreateMoveHook.hpp"
#include "Game/Interfaces.hpp"
#include "Game/SmokeEventListener.hpp"
#include "Game/TrialController.hpp"

#include <MinHook.h>
#include <cstdio>

namespace Smokes {

DWORD WINAPI RunSmokesThread(LPVOID ModuleParam) noexcept {
    auto* Module = static_cast<HMODULE>(ModuleParam);

    // Hard safety gate: refuse to load or install any hooks without -insecure.
    if (!Core::IsSafeEnvironment()) {
        ::OutputDebugStringA("[Smokes] Refusing to load: -insecure launch parameter not found.\n");
        ::FreeLibraryAndExitThread(Module, 0);
    }

    if (MH_Initialize() != MH_OK) {
        ::FreeLibraryAndExitThread(Module, 1);
    }

    Game::Cs2GameBridge Bridge;
    if (Bridge.Initialize()) {
        Game::TrialController Controller(Bridge);
        Game::SmokeEventListener EventListener(&Controller, &Bridge);
        Game::CreateMoveHook MoveHook;

        const bool EventsOk = EventListener.Register(Bridge.GetGameEventManager());
        const bool MoveOk = MoveHook.Install(&Controller);

        char Banner[256];
        std::snprintf(
            Banner,
            sizeof(Banner),
            "[Smokes] Loaded (-insecure). CreateMove=%s | Events=%s | Chat: !target here, !find, !stop, !demo, !status | END to unload.",
            MoveOk ? "OK" : "FAIL",
            EventsOk ? "OK" : "FAIL");
        Bridge.PrintChat(Banner);

        while ((::GetAsyncKeyState(VK_END) & 1) == 0) {
            ::Sleep(50);
        }

        // Uninstall hooks first so game thread cannot race with Stop()/Shutdown().
        EventListener.Unregister();
        MoveHook.Uninstall();
        Controller.Stop();
        Bridge.PrintChat("[Smokes] Unloaded cleanly.");
        Bridge.Shutdown();
    }

    MH_Uninitialize();
    ::FreeLibraryAndExitThread(Module, 0);
}

} // namespace Smokes

BOOL APIENTRY DllMain(HMODULE Module, DWORD Reason, LPVOID Reserved) {
    (void)Reserved;
    if (Reason == DLL_PROCESS_ATTACH) {
        ::DisableThreadLibraryCalls(Module);
        HANDLE Thread = ::CreateThread(
            nullptr,
            0,
            &Smokes::RunSmokesThread,
            Module,
            0,
            nullptr);
        if (Thread != nullptr) {
            ::CloseHandle(Thread);
        }
    }
    return TRUE;
}
