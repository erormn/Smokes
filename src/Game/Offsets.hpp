#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace Smokes::Game {

struct PatternTable {
    // engine2.dll (Build 14184, cs2-sdk.com)
    static constexpr std::uintptr_t kEngineToClientRva = 0x541B38;
    static constexpr std::size_t kExecuteClientCmdVTableIndex = 51;
    static constexpr std::size_t kGetLevelNameShortVTableIndex = 64;
    static constexpr std::string_view kExecuteClientCmd =
        "48 8B C4 48 89 58 08 48 89 68 10 48 89 70 18 57 41 56 41 57 48 81 EC ? ? ? ? 0F 29 70 D8 "
        "41 0F B6 E9";

    // client.dll (Build 14184, cs2-sdk.com)
    static constexpr std::uintptr_t kLocalPlayerPawnRva = 0x255E658;
    static constexpr std::uintptr_t kOldOriginOffset = 0x14A4;
    static constexpr std::uintptr_t kGameEventManagerRva = 0x2544440;
    static constexpr std::uintptr_t kCsgoInputRva = 0x2573B40;
    static constexpr std::uintptr_t kInputViewAnglesOffset = 0x688;
    static constexpr std::uintptr_t kUserCmdBaseOffset = 0x40;
    static constexpr std::uintptr_t kUserCmdButtonsValueOffset = 0x60;

    static constexpr std::string_view kGameTraceManagerPtr =
        "48 8B 0D ? ? ? ? 48 8B D0 C7 44 24 ? 04 00 00 00 48 C7 44 24 ? 01 30 1C 00";
    static constexpr std::string_view kTraceShape =
        "48 89 54 24 10 48 89 4C 24 08 55 53 56 57 41 54 41 56 41 57 48 8D AC 24 ? ? ? ? B8";
    static constexpr std::string_view kTraceInitFilter =
        "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 0F B6 41 ? 33 FF 24";
    static constexpr std::string_view kGetLocalPawn =
        "48 83 EC ? 83 F9 ? 75 ? 48 8B 0D ? ? ? ? 48 8D 54 24 ? ? ? ? FF 90 ? ? ? ? ? ? 48 63 C1 "
        "4C 8D 05";
    static constexpr std::string_view kGameEventManagerPtr = "48 39 05 ? ? ? ? 48 89 0D";
    static constexpr std::string_view kGameEventManagerAddListener =
        "48 89 5C 24 10 48 89 6C 24 18 56 57 41 56 48 83 EC ? 41 0F B6 E9 48 8D 99 ? ? ? ? 49 8B "
        "F0 4C 8B F2 48 8B F9";
    static constexpr std::string_view kCreateMove = "85 D2 0F 85 ? ? ? ? 48 8B C4 44 88 40 18";
    static constexpr std::string_view kGetUserCmdSequence = "48 83 EC 28 E8 ? ? ? ? 8B 80";
    static constexpr std::string_view kGetUserCmdBySeq =
        "40 53 48 83 EC ? 8B DA E8 ? ? ? ? 4C 8B C0";
    static constexpr std::string_view kHudChatPrintfCall = "E8 ? ? ? ? 49 8B 4E 20 BA ? ? ? ?";
    static constexpr std::string_view kFindHudElement =
        "40 53 48 83 EC 20 48 8B 05 ? ? ? ? 48 8B D9 48 85 C0 74 ? 48 89 5C 24 38";
    static constexpr std::string_view kDebugDrawCircle =
        "48 83 EC 78 F3 44 0F 2C 4A 08 0F B6 84 24 A0 00 00 00";
    static constexpr std::string_view kDebugDrawLine =
        "0F B6 44 24 30 88 44 24 30 E9 ? ? ? ? CC CC 48 83 EC 48";
};

[[nodiscard]] std::optional<std::size_t> ScanPattern(std::span<const std::byte> Buffer,
                                                     std::string_view Pattern) noexcept;

[[nodiscard]] void* FindModulePattern(const wchar_t* ModuleName, std::string_view Pattern) noexcept;

} // namespace Smokes::Game
