#include "Smokes.hpp"

#include "Core/SafetyGate.hpp"
#include "Core/ScopedHook.hpp"
#include "Game/CreateMoveHook.hpp"
#include "Game/Interfaces.hpp"
#include "Game/SmokeEventListener.hpp"
#include "Game/TrialController.hpp"

#include <MinHook.h>
#include <atomic>
#include <cstdio>
#include <string_view>

namespace Smokes {

namespace {
std::atomic<Game::SmokeEventListener*> g_ChatListener{nullptr};
Core::ScopedHook g_ExecCmdHook;

using ExecuteClientCmdFn = void(__fastcall*)(void*, unsigned int, const char*, char, std::int64_t,
                                             std::int64_t);

[[nodiscard]] std::string_view ExtractChatText(std::string_view Cmd) noexcept {
    if (Cmd.starts_with("say_team ")) {
        Cmd.remove_prefix(9);
    } else if (Cmd.starts_with("say ")) {
        Cmd.remove_prefix(4);
    } else {
        return {};
    }
    if (Cmd.size() >= 2 && Cmd.front() == '"' && Cmd.back() == '"') {
        Cmd.remove_prefix(1);
        Cmd.remove_suffix(1);
    }
    return Cmd;
}

void __fastcall ExecuteClientCmdDetour(void* Engine, unsigned int Slot, const char* Cmd,
                                       char Unrestricted, std::int64_t A5,
                                       std::int64_t A6) noexcept {
    if (Cmd != nullptr) {
        const auto Chat = ExtractChatText(Cmd);
        if (!Chat.empty() && Chat.front() == '!') {
            if (auto* Listener = g_ChatListener.load(std::memory_order_acquire);
                Listener != nullptr) {
                Listener->HandleChatMessage(Chat);
                return;
            }
        }
    }
    if (g_ExecCmdHook.IsActive()) {
        g_ExecCmdHook.GetOriginal<ExecuteClientCmdFn>()(Engine, Slot, Cmd, Unrestricted, A5, A6);
    }
}
} // namespace

DWORD WINAPI RunSmokesThread(LPVOID ModuleParam) noexcept {
    auto* Module = static_cast<HMODULE>(ModuleParam);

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

        g_ChatListener.store(&EventListener, std::memory_order_release);
        const bool ChatOk = g_ExecCmdHook.Install(Bridge.GetExecuteClientCmdFn(),
                                                  reinterpret_cast<void*>(&ExecuteClientCmdDetour));
        const bool EventsOk = EventListener.Register(Bridge.GetGameEventManager());
        const bool MoveOk = MoveHook.Install(&Controller);

        const bool TracerOk = (Bridge.GetWorldTracer() != nullptr);

        if (const auto Ver = Core::ReadCs2ClientVersion();
            Ver.has_value() && *Ver != Core::kExpectedClientVersion) {
            char WarnBuf[192];
            std::snprintf(WarnBuf, sizeof(WarnBuf),
                          "[Smokes] WARNING: CS2 ClientVersion=%s (expected %.*s) - offsets may "
                          "be stale!",
                          Ver->c_str(), static_cast<int>(Core::kExpectedClientVersion.size()),
                          Core::kExpectedClientVersion.data());
            Bridge.PrintChat(WarnBuf);
        }

        char Banner[256];
        std::snprintf(Banner, sizeof(Banner),
                      "[Smokes] Loaded (-insecure). CreateMove=%s | Events=%s | Chat=%s | "
                      "Tracer=%s | END to unload.",
                      MoveOk ? "OK" : "FAIL", EventsOk ? "OK" : "FAIL", ChatOk ? "OK" : "FAIL",
                      TracerOk ? "OK" : "FAIL");
        Bridge.PrintChat(Banner);

        while ((::GetAsyncKeyState(VK_END) & 1) == 0) {
            ::Sleep(50);
        }

        // Uninstall hooks first so game thread cannot race with Stop()/Shutdown().
        g_ChatListener.store(nullptr, std::memory_order_release);
        g_ExecCmdHook.Reset();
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
        HANDLE Thread = ::CreateThread(nullptr, 0, &Smokes::RunSmokesThread, Module, 0, nullptr);
        if (Thread != nullptr) {
            ::CloseHandle(Thread);
        }
    }
    return TRUE;
}
