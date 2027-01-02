#include "Game/Interfaces.hpp"

#include "Game/Offsets.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace Smokes::Game {

namespace {
using CreateInterfaceFn = void* (*)(const char* Name, int* ReturnCode);

[[nodiscard]] void* ResolveInterface(const wchar_t* ModuleName,
                                     const char* InterfaceName) noexcept {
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
[[nodiscard]] std::string SanitizeMapName(std::string_view Raw) noexcept {
    try {
        std::string Name(Raw);
        if (const auto Slash = Name.find_last_of("/\\"); Slash != std::string::npos) {
            Name = Name.substr(Slash + 1);
        }
        if (const auto Dot = Name.find('.'); Dot != std::string::npos) {
            Name = Name.substr(0, Dot);
        }
        return Name;
    } catch (...) {
        return {};
    }
}
[[nodiscard]] std::filesystem::path GetAssetSearchStartDir() noexcept {
    try {
        std::error_code Ec;
        const auto MetaPath = std::filesystem::temp_directory_path(Ec) / "smokefish_origin.txt";
        if (!Ec && std::filesystem::exists(MetaPath, Ec)) {
            std::FILE* F = nullptr;
            if (::fopen_s(&F, MetaPath.string().c_str(), "rb") == 0 && F != nullptr) {
                char Buf[512]{};
                const std::size_t N = std::fread(Buf, 1, sizeof(Buf) - 1, F);
                std::fclose(F);
                if (N > 0) {
                    std::filesystem::path OriginDir(std::string(Buf, N));
                    if (std::filesystem::exists(OriginDir, Ec)) {
                        return OriginDir;
                    }
                }
            }
        }
        HMODULE SelfMod = nullptr;
        if (::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                     GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                 reinterpret_cast<LPCWSTR>(&ResolveInterface), &SelfMod) != 0 &&
            SelfMod != nullptr) {
            wchar_t DllPathBuf[MAX_PATH]{};
            if (::GetModuleFileNameW(SelfMod, DllPathBuf, MAX_PATH) != 0) {
                return std::filesystem::path(DllPathBuf).parent_path();
            }
        }
    } catch (...) {
    }
    return {};
}
} // namespace

bool Cs2GameBridge::Initialize() noexcept {
    m_EngineClient = ResolveInterface(L"engine2.dll", "Source2EngineToClient001");
    m_ClientBase = reinterpret_cast<std::uintptr_t>(::GetModuleHandleW(L"client.dll"));
    if (m_ClientBase != 0) {
        if (void* Hit = FindModulePattern(L"client.dll", PatternTable::kGameEventManagerPtr);
            Hit != nullptr) {
            // 48 39 05 <disp32> -> RIP-relative address at Hit + 7 + disp32
            const auto Disp =
                *reinterpret_cast<const std::int32_t*>(static_cast<const std::byte*>(Hit) + 3);
            const auto* GlobalPtr =
                reinterpret_cast<void* const*>(static_cast<const std::byte*>(Hit) + 7 + Disp);
            m_GameEventManager = *GlobalPtr;
        }
        if (m_GameEventManager == nullptr) {
            m_GameEventManager =
                *reinterpret_cast<void**>(m_ClientBase + PatternTable::kGameEventManagerRva);
        }
        if (void* TraceHitPtr =
                FindModulePattern(L"client.dll", PatternTable::kGameTraceManagerPtr);
            TraceHitPtr != nullptr) {
            const auto Disp = *reinterpret_cast<const std::int32_t*>(
                static_cast<const std::byte*>(TraceHitPtr) + 3);
            const auto* GlobalPtr = reinterpret_cast<void* const*>(
                static_cast<const std::byte*>(TraceHitPtr) + 7 + Disp);
            m_TraceManager = *GlobalPtr;
        }
    }
    m_ExecuteClientCmdFn = FindModulePattern(L"engine2.dll", PatternTable::kExecuteClientCmd);
    m_GetLocalPawnFn = FindModulePattern(L"client.dll", PatternTable::kGetLocalPawn);
    m_TraceShapeFn = FindModulePattern(L"client.dll", PatternTable::kTraceShape);
    m_TraceInitFilterFn = FindModulePattern(L"client.dll", PatternTable::kTraceInitFilter);
    m_FindHudElementFn = FindModulePattern(L"client.dll", PatternTable::kFindHudElement);
    m_DebugDrawCircleFn = FindModulePattern(L"client.dll", PatternTable::kDebugDrawCircle);
    m_DebugDrawLineFn = FindModulePattern(L"client.dll", PatternTable::kDebugDrawLine);
    if (void* CallSite = FindModulePattern(L"client.dll", PatternTable::kHudChatPrintfCall);
        CallSite != nullptr) {
        const auto Rel = *reinterpret_cast<const std::int32_t*>(
            reinterpret_cast<const std::uint8_t*>(CallSite) + 1);
        m_HudChatPrintfFn = reinterpret_cast<std::uint8_t*>(CallSite) + 5 + Rel;

        // Inside HudChatPrintf, locate `44 8B C3 E8 <rel32>` (mov r8d, ebx; call AppendChatText)
        // which accepts raw Panorama HTML when its 4th parameter is non-empty.
        const auto* FnBytes = static_cast<const std::uint8_t*>(m_HudChatPrintfFn);
        for (std::size_t Off = 0xB0; Off < 0x110; ++Off) {
            if (FnBytes[Off] == 0x44 && FnBytes[Off + 1] == 0x8B && FnBytes[Off + 2] == 0xC3 &&
                FnBytes[Off + 3] == 0xE8) {
                const auto AppendRel = *reinterpret_cast<const std::int32_t*>(FnBytes + Off + 4);
                m_HudChatAppendFn = const_cast<std::uint8_t*>(FnBytes + Off + 8 + AppendRel);
                break;
            }
        }
    }
    if (m_ExecuteClientCmdFn == nullptr && m_EngineClient != nullptr) {
        auto** VTable = *reinterpret_cast<void***>(m_EngineClient);
        if (VTable != nullptr) {
            m_ExecuteClientCmdFn = VTable[PatternTable::kExecuteClientCmdVTableIndex];
        }
    }
    if (HMODULE Tier0 = ::GetModuleHandleW(L"tier0.dll"); Tier0 != nullptr) {
        m_Tier0MsgFn = reinterpret_cast<void*>(::GetProcAddress(Tier0, "Msg"));
        m_Tier0ConColorMsgFn =
            reinterpret_cast<void*>(::GetProcAddress(Tier0, "?ConColorMsg@@YAXAEBVColor@@PEBDZZ"));
        m_Tier0WarningFn = reinterpret_cast<void*>(::GetProcAddress(Tier0, "Warning"));
    }
    m_Initialized = (m_EngineClient != nullptr && m_ExecuteClientCmdFn != nullptr);

    if (const std::string ActiveMap = GetCurrentMapName(); !ActiveMap.empty()) {
        (void)LoadOfflineMap(ActiveMap);
    }

    return m_Initialized;
}

std::string Cs2GameBridge::GetCurrentMapName() const noexcept {
    if (m_EngineClient == nullptr) {
        return {};
    }
    auto** VTable = *reinterpret_cast<void***>(m_EngineClient);
    if (VTable == nullptr || VTable[PatternTable::kGetLevelNameShortVTableIndex] == nullptr) {
        return {};
    }
    using GetLevelNameShortFn = const char*(__fastcall*)(void*);
    const char* Raw = reinterpret_cast<GetLevelNameShortFn>(
        VTable[PatternTable::kGetLevelNameShortVTableIndex])(m_EngineClient);
    if (Raw == nullptr || Raw[0] == '\0') {
        return {};
    }
    return SanitizeMapName(Raw);
}

bool Cs2GameBridge::LoadOfflineMap(std::string_view MapName) noexcept {
    const std::string Clean = SanitizeMapName(MapName);
    if (Clean.empty()) {
        return false;
    }

    std::filesystem::path Dir = GetAssetSearchStartDir();
    if (Dir.empty()) {
        return false;
    }
    const std::string FileName = Clean + ".s2mg";
    for (int Depth = 0; Depth < 5 && !Dir.empty(); ++Depth) {
        const auto Candidate = Dir / "maps" / FileName;
        if (std::filesystem::exists(Candidate)) {
            if (auto Loaded = Map::MapGeometry::LoadFromFile(Candidate); Loaded.has_value()) {
                std::scoped_lock Lock(m_MapMutex);
                m_OfflineMap = std::make_shared<const Map::MapGeometry>(std::move(*Loaded));
                m_LoadedMapName = Clean;
                return true;
            }
            break;
        }
        Dir = Dir.parent_path();
    }

    std::scoped_lock Lock(m_MapMutex);
    m_OfflineMap.reset();
    m_LoadedMapName.clear();
    return false;
}

void Cs2GameBridge::Shutdown() noexcept {
    m_EngineClient = nullptr;
    m_GameEventManager = nullptr;
    m_ExecuteClientCmdFn = nullptr;
    m_GetLocalPawnFn = nullptr;
    m_TraceManager = nullptr;
    m_TraceShapeFn = nullptr;
    m_TraceInitFilterFn = nullptr;
    m_Tier0MsgFn = nullptr;
    m_Tier0ConColorMsgFn = nullptr;
    m_Tier0WarningFn = nullptr;
    m_FindHudElementFn = nullptr;
    m_HudChatPrintfFn = nullptr;
    m_HudChatAppendFn = nullptr;
    m_DebugDrawCircleFn = nullptr;
    m_DebugDrawLineFn = nullptr;
    {
        std::scoped_lock Lock(m_MapMutex);
        m_OfflineMap.reset();
        m_LoadedMapName.clear();
    }
    m_ClientBase = 0;
    m_Initialized = false;
}

void Cs2GameBridge::ExecuteCommand(std::string_view Cmd) noexcept {
    if (m_EngineClient == nullptr || m_ExecuteClientCmdFn == nullptr || Cmd.empty()) {
        return;
    }
    using ExecuteClientCmdFn =
        void(__fastcall*)(void*, unsigned int, const char*, char, std::int64_t, std::int64_t);
    char Buf[512];
    const std::size_t Len = (Cmd.size() < sizeof(Buf) - 1) ? Cmd.size() : (sizeof(Buf) - 1);
    std::memcpy(Buf, Cmd.data(), Len);
    Buf[Len] = '\0';
    reinterpret_cast<ExecuteClientCmdFn>(m_ExecuteClientCmdFn)(m_EngineClient, 0, Buf, 1, 0, 0);
}

void Cs2GameBridge::SetTimescale(float Scale) noexcept {
    char Buf[64];
    std::snprintf(Buf, sizeof(Buf), "host_timescale %.2f", static_cast<double>(Scale));
    ExecuteCommand(Buf);
}

void Cs2GameBridge::SetMouseButtons(bool LmbDown, bool RmbDown) noexcept {
    INPUT Inputs[2]{};
    UINT Count = 0;
    static bool s_PrevLmb = false;
    static bool s_PrevRmb = false;
    if (LmbDown != s_PrevLmb) {
        Inputs[Count].type = INPUT_MOUSE;
        Inputs[Count].mi.dwFlags = LmbDown ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
        ++Count;
        s_PrevLmb = LmbDown;
    }
    if (RmbDown != s_PrevRmb) {
        Inputs[Count].type = INPUT_MOUSE;
        Inputs[Count].mi.dwFlags = RmbDown ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
        ++Count;
        s_PrevRmb = RmbDown;
    }
    if (Count > 0) {
        ::SendInput(Count, Inputs, sizeof(INPUT));
    }
}

void Cs2GameBridge::ZeroVelocity() noexcept {
    // Fallback settle ticks in TrialController::OnTick handle residual velocity safely.
}

void Cs2GameBridge::PrintConsoleColored(std::uint8_t R, std::uint8_t G, std::uint8_t B,
                                        std::string_view Msg) noexcept {
    if (Msg.empty()) {
        return;
    }
    char Buf[768];
    const std::size_t Len = (Msg.size() < sizeof(Buf) - 2) ? Msg.size() : (sizeof(Buf) - 2);
    std::memcpy(Buf, Msg.data(), Len);
    Buf[Len] = '\n';
    Buf[Len + 1] = '\0';

    if (m_Tier0ConColorMsgFn != nullptr) {
        struct SourceColor {
            std::uint8_t R, G, B, A;
        };
        using ConColorMsgFn = void(__cdecl*)(const SourceColor&, const char*, ...);
        const SourceColor Col{R, G, B, 255};
        reinterpret_cast<ConColorMsgFn>(m_Tier0ConColorMsgFn)(Col, "%s", Buf);
        return;
    }
    if (R > 200 && G > 180 && B < 100 && m_Tier0WarningFn != nullptr) {
        using WarnFn = void(__cdecl*)(const char*, ...);
        reinterpret_cast<WarnFn>(m_Tier0WarningFn)("%s", Buf);
        return;
    }
    if (m_Tier0MsgFn != nullptr) {
        using MsgFn = void(__cdecl*)(const char*, ...);
        reinterpret_cast<MsgFn>(m_Tier0MsgFn)("%s", Buf);
    }
}

void Cs2GameBridge::PrintHudChatOnly(std::string_view Msg) noexcept {
    if (Msg.empty() || m_FindHudElementFn == nullptr || m_HudChatPrintfFn == nullptr) {
        return;
    }
    using FindHudFn = void*(__fastcall*)(const char*);
    using HudChatPrintfFn = void(__cdecl*)(void*, int, const char*, ...);
    if (void* ChatObj = reinterpret_cast<FindHudFn>(m_FindHudElementFn)("CCSGO_HudChat");
        ChatObj != nullptr) {
        char ChatBuf[512];
        const std::size_t Len =
            (Msg.size() < sizeof(ChatBuf) - 8) ? Msg.size() : (sizeof(ChatBuf) - 8);
        // If caller already provided CS2 color codes (leading space + color byte), pass through;
        // otherwise print in white (\x01).
        if (Len >= 2 && Msg[0] == ' ' && static_cast<unsigned char>(Msg[1]) < 0x20) {
            std::snprintf(ChatBuf, sizeof(ChatBuf), "%.*s", static_cast<int>(Len), Msg.data());
        } else {
            std::snprintf(ChatBuf, sizeof(ChatBuf), " \x01%.*s", static_cast<int>(Len), Msg.data());
        }
        reinterpret_cast<HudChatPrintfFn>(m_HudChatPrintfFn)(ChatObj, 0, "%s", ChatBuf);
    }
}

bool Cs2GameBridge::PrintHudChatHtml(std::string_view HtmlMsg) noexcept {
    if (HtmlMsg.empty() || m_FindHudElementFn == nullptr || m_HudChatAppendFn == nullptr) {
        return false;
    }
    using FindHudFn = void*(__fastcall*)(const char*);
    void* ChatElem = reinterpret_cast<FindHudFn>(m_FindHudElementFn)("CCSGO_HudVoiceStatus");
    if (ChatElem == nullptr) {
        return false;
    }
    // AppendChatText expects the CCSGO_HudVoiceStatus base pointer (CHudElement - 0x20).
    void* HudChatBase = static_cast<std::uint8_t*>(ChatElem) - 0x20;
    char Buf[768];
    const std::size_t Len = (HtmlMsg.size() < sizeof(Buf) - 1) ? HtmlMsg.size() : (sizeof(Buf) - 1);
    std::memcpy(Buf, HtmlMsg.data(), Len);
    Buf[Len] = '\0';

    using AppendChatTextFn = void(__fastcall*)(void*, const char*, int, const char*);
    reinterpret_cast<AppendChatTextFn>(m_HudChatAppendFn)(HudChatBase, Buf, 0, "1");
    return true;
}

void Cs2GameBridge::PrintConsoleOnly(std::string_view Msg) noexcept {
    if (m_Tier0MsgFn == nullptr || Msg.empty()) {
        return;
    }
    using MsgFn = void(__cdecl*)(const char*, ...);
    char Buf[512];
    const std::size_t Len = (Msg.size() < sizeof(Buf) - 2) ? Msg.size() : (sizeof(Buf) - 2);
    std::memcpy(Buf, Msg.data(), Len);
    Buf[Len] = '\n';
    Buf[Len + 1] = '\0';
    reinterpret_cast<MsgFn>(m_Tier0MsgFn)("%s", Buf);
}

void Cs2GameBridge::PrintChat(std::string_view Msg) noexcept {
    PrintConsoleOnly(Msg);
    PrintHudChatOnly(Msg);
}

Vec3 Cs2GameBridge::GetPlayerPos() const noexcept {
    std::uintptr_t PawnPtr = 0;
    if (m_GetLocalPawnFn != nullptr) {
        using GetLocalPawnFn = void*(__fastcall*)(int);
        PawnPtr =
            reinterpret_cast<std::uintptr_t>(reinterpret_cast<GetLocalPawnFn>(m_GetLocalPawnFn)(0));
    } else if (m_ClientBase != 0) {
        PawnPtr = *reinterpret_cast<const std::uintptr_t*>(m_ClientBase +
                                                           PatternTable::kLocalPlayerPawnRva);
    }
    if (PawnPtr == 0) {
        return Vec3{};
    }
    return *reinterpret_cast<const Vec3*>(PawnPtr + PatternTable::kOldOriginOffset);
}

std::optional<Vec3> Cs2GameBridge::RaycastTarget() const noexcept {
    return std::nullopt;
}

std::optional<Optimizer::TraceHit> Cs2GameBridge::RaycastFromView(Angle ViewAngles) const noexcept {
    if (m_TraceManager == nullptr || m_TraceShapeFn == nullptr) {
        return std::nullopt;
    }
    const Vec3 Origin = GetPlayerPos();
    if (Origin.X == 0.0f && Origin.Y == 0.0f && Origin.Z == 0.0f) {
        return std::nullopt;
    }
    constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
    const float PitchRad = ViewAngles.Pitch * kDegToRad;
    const float YawRad = ViewAngles.Yaw * kDegToRad;
    const float CosPitch = std::cos(PitchRad);
    const Vec3 Forward{CosPitch * std::cos(YawRad), CosPitch * std::sin(YawRad),
                       -std::sin(PitchRad)};

    const Vec3 EyePos{Origin.X, Origin.Y, Origin.Z + 64.0f};
    constexpr float kMaxRayDist = 8192.0f;
    const Vec3 EndPos{EyePos.X + Forward.X * kMaxRayDist, EyePos.Y + Forward.Y * kMaxRayDist,
                      EyePos.Z + Forward.Z * kMaxRayDist};
    const auto Hit = TraceHull(EyePos, EndPos, 0.0f);
    if (Hit.Fraction < 1.0f) {
        return Hit;
    }
    return std::nullopt;
}

void Cs2GameBridge::DrawCircle(Vec3 Center, float Radius, int R, int G, int B, float Alpha,
                               float Duration, bool NoDepthTest) noexcept {
    if (m_DebugDrawCircleFn == nullptr) {
        return;
    }
    using DebugDrawCircleFn =
        void(__fastcall*)(const Vec3*, const Vec3*, float, float, bool, float);
    const Vec3 Rgb{static_cast<float>(R), static_cast<float>(G), static_cast<float>(B)};
    reinterpret_cast<DebugDrawCircleFn>(m_DebugDrawCircleFn)(&Center, &Rgb, Alpha, Radius,
                                                             NoDepthTest, Duration);
}

void Cs2GameBridge::DrawLine(Vec3 Start, Vec3 End, int R, int G, int B, float Duration,
                             bool NoDepthTest) noexcept {
    if (m_DebugDrawLineFn == nullptr) {
        return;
    }
    using DebugDrawLineFn = void(__fastcall*)(const Vec3*, const Vec3*, int, int, int, bool, float);
    reinterpret_cast<DebugDrawLineFn>(m_DebugDrawLineFn)(&Start, &End, R, G, B, NoDepthTest,
                                                         Duration);
}

Optimizer::TraceHit Cs2GameBridge::TraceHull(Vec3 Start, Vec3 End,
                                             float HalfExtent) const noexcept {
    Optimizer::TraceHit Out{End, Vec3{0.0f, 0.0f, 1.0f}, 1.0f};
    if (m_TraceManager == nullptr || m_TraceShapeFn == nullptr) {
        return Out;
    }

    struct alignas(16) Source2TraceFilter {
        std::byte Raw[0x50]{};
    };
    struct alignas(16) Source2GameTrace {
        std::byte Raw[0xC0]{};
    };

    const Source2Ray Ray = BuildSource2Ray(HalfExtent);

    Source2TraceFilter Filter{};
    if (m_TraceInitFilterFn != nullptr) {
        using InitFilterFn =
            void(__fastcall*)(void*, void*, std::uint64_t, std::uint8_t, std::uint16_t);
        void* LocalPawn = nullptr;
        if (m_GetLocalPawnFn != nullptr) {
            using GetLocalPawnFn = void*(__fastcall*)(int);
            LocalPawn = reinterpret_cast<GetLocalPawnFn>(m_GetLocalPawnFn)(0);
        }
        reinterpret_cast<InitFilterFn>(m_TraceInitFilterFn)(&Filter, LocalPawn, 0x1C3003ULL, 4, 7);
    }

    Source2GameTrace Trace{};
    using TraceShapeFn =
        bool(__fastcall*)(void*, const Source2Ray*, const Vec3*, const Vec3*, void*, void*);
    reinterpret_cast<TraceShapeFn>(m_TraceShapeFn)(m_TraceManager, &Ray, &Start, &End, &Filter,
                                                   &Trace);

    const float Fraction = *reinterpret_cast<const float*>(Trace.Raw + 0xAC);
    if (Fraction < 1.0f && Fraction >= 0.0f) {
        Out.Fraction = Fraction;
        Out.EndPos = *reinterpret_cast<const Vec3*>(Trace.Raw + 0x84);
        Out.Normal = *reinterpret_cast<const Vec3*>(Trace.Raw + 0x90);
    }
    return Out;
}

[[nodiscard]] std::string SanitizeMapName(std::string_view Raw) noexcept {
    try {
        std::string Name(Raw);
        if (const auto Slash = Name.find_last_of("/\\"); Slash != std::string::npos) {
            Name = Name.substr(Slash + 1);
        }
        if (const auto Dot = Name.find('.'); Dot != std::string::npos) {
            Name = Name.substr(0, Dot);
        }
        return Name;
    } catch (...) {
        return {};
    }
}
[[nodiscard]] std::filesystem::path GetAssetSearchStartDir() noexcept {
    try {
        std::error_code Ec;
        const auto MetaPath = std::filesystem::temp_directory_path(Ec) / "smokefish_origin.txt";
        if (!Ec && std::filesystem::exists(MetaPath, Ec)) {
            std::FILE* F = nullptr;
            if (::fopen_s(&F, MetaPath.string().c_str(), "rb") == 0 && F != nullptr) {
                char Buf[512]{};
                const std::size_t N = std::fread(Buf, 1, sizeof(Buf) - 1, F);
                std::fclose(F);
                if (N > 0) {
                    std::filesystem::path OriginDir(std::string(Buf, N));
                    if (std::filesystem::exists(OriginDir, Ec)) {
                        return OriginDir;
                    }
                }
            }
        }
        HMODULE SelfMod = nullptr;
        if (::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                     GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                 reinterpret_cast<LPCWSTR>(&ResolveInterface), &SelfMod) != 0 &&
            SelfMod != nullptr) {
            wchar_t DllPathBuf[MAX_PATH]{};
            if (::GetModuleFileNameW(SelfMod, DllPathBuf, MAX_PATH) != 0) {
                return std::filesystem::path(DllPathBuf).parent_path();
            }
        }
    } catch (...) {
    }
    return {};
}
} // namespace Smokes::Game
