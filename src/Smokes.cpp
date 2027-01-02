#include "Smokes.hpp"

#include "Core/SafetyGate.hpp"
#include "Core/ScopedHook.hpp"
#include "Game/CreateMoveHook.hpp"
#include "Game/Dx11LogoOverlay.hpp"
#include "Game/Interfaces.hpp"
#include "Game/SmokeEventListener.hpp"
#include "Game/TrialController.hpp"

#include <MinHook.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <string_view>

namespace Smokes {

namespace {
std::atomic<Game::SmokeEventListener*> g_ChatListener{nullptr};
std::atomic<Game::TrialController*> g_Controller{nullptr};
Core::ScopedHook g_ExecCmdHook;
Core::ScopedHook g_RawInputHook;

using ExecuteClientCmdFn = void(__fastcall*)(void*, unsigned int, const char*, char, std::int64_t,
                                             std::int64_t);
using GetRawInputBufferFn = UINT(WINAPI*)(PRAWINPUT, PUINT, UINT);

UINT WINAPI GetRawInputBufferDetour(PRAWINPUT Data, PUINT Size, UINT SizeHeader) noexcept {
    const UINT Count =
        g_RawInputHook.IsActive()
            ? g_RawInputHook.GetOriginal<GetRawInputBufferFn>()(Data, Size, SizeHeader)
            : static_cast<UINT>(-1);
    if (Data != nullptr && Count > 0 && Count != static_cast<UINT>(-1)) {
        if (auto* Ctrl = g_Controller.load(std::memory_order_acquire);
            Ctrl != nullptr && Ctrl->ShouldSwallowAttack()) {
            constexpr USHORT kMouseButtonsMask =
                RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_LEFT_BUTTON_UP | RI_MOUSE_RIGHT_BUTTON_DOWN |
                RI_MOUSE_RIGHT_BUTTON_UP;
            const bool Picking = Ctrl->IsPickingTarget();
            PRAWINPUT Cur = Data;
            for (UINT I = 0; I < Count; ++I) {
                if (Cur->header.dwType == RIM_TYPEMOUSE) {
                    if (Picking && (Cur->data.mouse.usButtonFlags & RI_MOUSE_WHEEL) != 0) {
                        const SHORT Delta = static_cast<SHORT>(Cur->data.mouse.usButtonData);
                        const int Notches = (Delta >= 0)
                                                ? ((Delta + WHEEL_DELTA / 2) / WHEEL_DELTA)
                                                : ((Delta - WHEEL_DELTA / 2) / WHEEL_DELTA);
                        Ctrl->OnPickScroll(Notches);
                        Cur->data.mouse.usButtonFlags &= static_cast<USHORT>(~RI_MOUSE_WHEEL);
                    }
                    Cur->data.mouse.usButtonFlags &= static_cast<USHORT>(~kMouseButtonsMask);
                }
                const auto NextAddr =
                    (reinterpret_cast<std::uintptr_t>(Cur) + Cur->header.dwSize + 7u) &
                    ~std::uintptr_t{7u};
                Cur = reinterpret_cast<PRAWINPUT>(NextAddr);
            }
        }
    }
    return Count;
}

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
        const std::string_view CmdView(Cmd);
        if (auto* Ctrl = g_Controller.load(std::memory_order_acquire);
            Ctrl != nullptr && Ctrl->ShouldSwallowAttack()) {
            if (CmdView.starts_with("+attack") || CmdView.starts_with("-attack")) {
                return;
            }
        }
        const auto Chat = ExtractChatText(CmdView);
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

    HANDLE InstanceMutex = ::CreateMutexW(nullptr, TRUE, L"Local\\SmokeFish_ActiveInstance");
    if (InstanceMutex == nullptr || ::GetLastError() == ERROR_ALREADY_EXISTS) {
        if (InstanceMutex != nullptr) {
            ::CloseHandle(InstanceMutex);
        }
        ::OutputDebugStringA("[SmokeFish] Already loaded; press END to unload first.\n");
        ::FreeLibraryAndExitThread(Module, 0);
    }

    if (!Core::IsSafeEnvironment()) {
        ::CloseHandle(InstanceMutex);
        ::OutputDebugStringA(
            "[SmokeFish] Refusing to load: -insecure launch parameter not found.\n");
        ::FreeLibraryAndExitThread(Module, 0);
    }

    if (MH_Initialize() != MH_OK) {
        ::CloseHandle(InstanceMutex);
        ::FreeLibraryAndExitThread(Module, 1);
    }

    const auto LoadStart = std::chrono::steady_clock::now();
    Game::Cs2GameBridge Bridge;
    if (Bridge.Initialize()) {
        Game::TrialController Controller(Bridge);
        Game::SmokeEventListener EventListener(&Controller, &Bridge);
        Game::CreateMoveHook MoveHook;
        Game::Dx11LogoOverlay LogoOverlay;

        g_ChatListener.store(&EventListener, std::memory_order_release);
        g_Controller.store(&Controller, std::memory_order_release);
        const bool ChatOk = g_ExecCmdHook.Install(Bridge.GetExecuteClientCmdFn(),
                                                  reinterpret_cast<void*>(&ExecuteClientCmdDetour));
        if (HMODULE User32 = ::GetModuleHandleW(L"user32.dll"); User32 != nullptr) {
            if (void* RawInputFn =
                    reinterpret_cast<void*>(::GetProcAddress(User32, "GetRawInputBuffer"));
                RawInputFn != nullptr) {
                (void)g_RawInputHook.Install(RawInputFn,
                                             reinterpret_cast<void*>(&GetRawInputBufferDetour));
            }
        }
        const bool EventsOk = EventListener.Register(Bridge.GetGameEventManager());
        const bool MoveOk = MoveHook.Install(&Controller);
        (void)LogoOverlay.Install(5.0f);

        const bool TracerOk = (Bridge.GetWorldTracer() != nullptr);
        const bool MapBvhOk = (Bridge.GetOfflineTracer() != nullptr);
        const auto ClientVer = Core::ReadCs2ClientVersion();
        const std::string VerStr = ClientVer.value_or("unknown");
        const auto LoadMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - LoadStart)
                                .count();

        constexpr std::string_view kAsciiBanner =
            "\n"
            " _____                 _        ______ _     _\n"
            "/  ___|               | |       |  ___(_)   | |\n"
            "\\ `--. _ __ ___   ___ | | _____ | |_   _ ___| |__\n"
            " `--. \\ '_ ` _ \\ / _ \\| |/ / _ \\|  _| | / __| '_ \\\n"
            "/\\__/ / | | | | | (_) |   <  __/| |   | \\__ \\ | | |\n"
            "\\____/|_| |_| |_|\\___/|_|\\_\\___|\\_|   |_|___/_| |_|";
        Bridge.PrintConsoleColored(220, 225, 235, kAsciiBanner);

        char LoadedBuf[280];
        std::snprintf(LoadedBuf, sizeof(LoadedBuf),
                      "Loaded in %lldms! (Ver=%s | CreateMove=%s | Events=%s | Chat=%s | "
                      "Tracer=%s | MapBVH=%s | HudChat=%s | END to unload)",
                      static_cast<long long>(LoadMs), VerStr.c_str(), MoveOk ? "OK" : "FAIL",
                      EventsOk ? "OK" : "FAIL", ChatOk ? "OK" : "FAIL", TracerOk ? "OK" : "FAIL",
                      MapBvhOk ? "OK" : "NONE", Bridge.HasHudChat() ? "OK" : "FAIL");
        Bridge.PrintConsoleColored(80, 220, 100, LoadedBuf);
        char ChatHeaderBuf[256];
        std::snprintf(ChatHeaderBuf, sizeof(ChatHeaderBuf),
                      "<font color='#FFFFFF'>[SmokeFish] </font>"
                      "<font color='#5E98D9'>SmokeFish</font>"
                      "<font color='#FFFFFF'> - </font>"
                      "<font color='#E4AE39'>%s</font>",
                      VerStr.c_str());
        if (!Bridge.PrintHudChatHtml(ChatHeaderBuf)) {
            std::snprintf(ChatHeaderBuf, sizeof(ChatHeaderBuf),
                          " \x01[SmokeFish] \x0BSmokeFish\x01 - \x09%s\x01", VerStr.c_str());
            Bridge.PrintHudChatOnly(ChatHeaderBuf);
        }

        char ChatLoadedBuf[160];
        std::snprintf(ChatLoadedBuf, sizeof(ChatLoadedBuf),
                      " \x01[SmokeFish] Loaded in \x04%lld\x01ms!", static_cast<long long>(LoadMs));
        Bridge.PrintHudChatOnly(ChatLoadedBuf);

        if (const std::string MapName = Bridge.GetLoadedMapName(); !MapName.empty()) {
            const std::uint32_t Tris = Bridge.GetLoadedMapTriCount();
            char MapHudBuf[192];
            std::snprintf(MapHudBuf, sizeof(MapHudBuf),
                          " \x01[SmokeFish] Loaded \x04%s\x01 BVH (\x04%u\x01 tris) into memory.",
                          MapName.c_str(), Tris);
            Bridge.PrintHudChatOnly(MapHudBuf);
            char MapConBuf[192];
            std::snprintf(MapConBuf, sizeof(MapConBuf),
                          "[SmokeFish] Loaded %s BVH (%u tris) into memory.", MapName.c_str(),
                          Tris);
            Bridge.PrintConsoleOnly(MapConBuf);
        }

        if (ClientVer.has_value() && *ClientVer != Core::kExpectedClientVersion) {
            char WarnLine[256];
            std::snprintf(WarnLine, sizeof(WarnLine),
                          "Warn! CS2 ClientVersion=%s (expected %.*s) - offsets may be outdated.",
                          ClientVer->c_str(), static_cast<int>(Core::kExpectedClientVersion.size()),
                          Core::kExpectedClientVersion.data());
            Bridge.PrintConsoleColored(255, 210, 60, WarnLine);

            char WarnBuf[384];
            std::snprintf(
                WarnBuf, sizeof(WarnBuf),
                "Counter-Strike 2 has updated since this build of SmokeFish was released.\n\n"
                "Detected CS2 version: %s\n"
                "Supported version: %.*s\n\n"
                "Some features may not work or could crash the game. "
                "Update SmokeFish or press END to unload.",
                ClientVer->c_str(), static_cast<int>(Core::kExpectedClientVersion.size()),
                Core::kExpectedClientVersion.data());
            ::MessageBoxA(nullptr, WarnBuf, "SmokeFish - CS2 Update Detected",
                          MB_OK | MB_ICONWARNING | MB_TOPMOST);
        }

        while ((::GetAsyncKeyState(VK_END) & 1) == 0) {
            if ((::GetAsyncKeyState(VK_F2) & 1) != 0) {
                EventListener.HandleChatMessage("!pick");
            }
            if ((::GetAsyncKeyState(VK_F3) & 1) != 0) {
                EventListener.HandleChatMessage("!pick origin");
            }
            ::Sleep(50);
        }

        // Uninstall hooks first so game thread cannot race with Stop()/Shutdown().
        g_ChatListener.store(nullptr, std::memory_order_release);
        g_Controller.store(nullptr, std::memory_order_release);
        g_RawInputHook.Reset();
        g_ExecCmdHook.Reset();
        LogoOverlay.Uninstall();
        EventListener.Unregister();
        MoveHook.Uninstall();
        Controller.Stop();
        Bridge.PrintChat("[SmokeFish] Unloaded cleanly.");
        Bridge.Shutdown();
    }

    MH_Uninitialize();
    ::ReleaseMutex(InstanceMutex);
    ::CloseHandle(InstanceMutex);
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
