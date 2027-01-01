#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>

namespace Smokes::Game {

struct PatternTable {
    static constexpr std::string_view kCreateMove = "48 8B C4 4C 89 40 18 48 89 48 08 55 53 56 57";
    static constexpr std::string_view kChatPrint = "48 89 5C 24 ? 57 48 83 EC 20 48 8B DA 48 8B F9";
};

[[nodiscard]] std::optional<std::size_t> ScanPattern(
    std::span<const std::byte> Buffer,
    std::string_view Pattern) noexcept;

[[nodiscard]] void* FindModulePattern(
    const wchar_t* ModuleName,
    std::string_view Pattern) noexcept;

} // namespace Smokes::Game
