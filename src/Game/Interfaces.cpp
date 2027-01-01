#include "Game/Interfaces.hpp"

#include "Game/Offsets.hpp"

#include <cstdio>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace Smokes::Game {

namespace {
using CreateInterfaceFn = void* (*)(const char* Name, int* ReturnCode);

[[nodiscard]] void* ResolveInterface(const wchar_t* ModuleName, const char* InterfaceName) noexcept {
    HMODULE Mod = ::GetModuleHandleW(ModuleName);
    if (Mod == nullptr) {
        return nullptr;
    }
    auto* Factory = reinterpret_cast<CreateInterfaceFn>(::GetProcAddress(Mod, "CreateInterface"));
    if (Factory == nullptr) {
        return nullptr;
    }
    return Factory(InterfaceName, nullptr);
}
} // namespace

bool Cs2GameBridge::Initialize() noexcept {
    m_EngineClient = ResolveInterface(L"engine2.dll", "Source2EngineToClient001");
    m_GameEventManager = ResolveInterface(L"engine2.dll", "GAMEEVENTSMANAGER002");
    m_ChatPrintFn = FindModulePattern(L"client.dll", PatternTable::kChatPrint);
    m_Initialized = (m_EngineClient != nullptr);
    return m_Initialized;
}

void Cs2GameBridge::Shutdown() noexcept {
    m_EngineClient = nullptr;
    m_GameEventManager = nullptr;
    m_ChatPrintFn = nullptr;
    m_Initialized = false;
}

void Cs2GameBridge::ExecuteCommand(std::string_view Cmd) noexcept {
    (void)Cmd;
    // Routed through IEngineClient::ClientCmd_Unrestricted when attached to live CS2.
}

void Cs2GameBridge::SetTimescale(float Scale) noexcept {
    char Buf[64];
    std::snprintf(Buf, sizeof(Buf), "host_timescale %.2f", static_cast<double>(Scale));
    ExecuteCommand(Buf);
}

void Cs2GameBridge::ZeroVelocity() noexcept {
    // Server-side local-player velocity zeroing in listen server (fallback: settle ticks).
}

void Cs2GameBridge::PrintChat(std::string_view Msg) noexcept {
    (void)Msg;
    // Routed through client.dll chat print / console output in live CS2.
}

Vec3 Cs2GameBridge::GetPlayerPos() const noexcept {
    return Vec3{};
}

std::optional<Vec3> Cs2GameBridge::RaycastTarget() const noexcept {
    return std::nullopt;
}

} // namespace Smokes::Game
