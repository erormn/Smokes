#include "Game/Offsets.hpp"

#include <charconv>
#include <cstdint>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace Smokes::Game {

namespace {

struct PatternByte {
    std::byte Value{};
    bool Wildcard = false;
};

[[nodiscard]] std::vector<PatternByte> ParsePattern(std::string_view Pattern) {
    std::vector<PatternByte> Out;
    std::size_t Pos = 0;
    while (Pos < Pattern.size()) {
        while (Pos < Pattern.size() && Pattern[Pos] == ' ') {
            ++Pos;
        }
        if (Pos >= Pattern.size()) {
            break;
        }
        const std::size_t Start = Pos;
        while (Pos < Pattern.size() && Pattern[Pos] != ' ') {
            ++Pos;
        }
        const auto Tok = Pattern.substr(Start, Pos - Start);
        if (Tok == "?" || Tok == "??") {
            Out.push_back(PatternByte{std::byte{0}, true});
        } else {
            unsigned int Parsed = 0;
            const auto [Ptr, Ec] = std::from_chars(Tok.data(), Tok.data() + Tok.size(), Parsed, 16);
            if (Ec != std::errc{} || Ptr != Tok.data() + Tok.size() || Parsed > 0xFFu) {
                return {};
            }
            Out.push_back(PatternByte{static_cast<std::byte>(Parsed), false});
        }
    }
    return Out;
}

} // namespace

std::optional<std::size_t> ScanPattern(std::span<const std::byte> Buffer,
                                       std::string_view Pattern) noexcept {
    try {
        const auto Bytes = ParsePattern(Pattern);
        if (Bytes.empty() || Bytes.size() > Buffer.size()) {
            return std::nullopt;
        }
        const std::size_t Limit = Buffer.size() - Bytes.size();
        for (std::size_t I = 0; I <= Limit; ++I) {
            bool Match = true;
            for (std::size_t J = 0; J < Bytes.size(); ++J) {
                if (!Bytes[J].Wildcard && Buffer[I + J] != Bytes[J].Value) {
                    Match = false;
                    break;
                }
            }
            if (Match) {
                return I;
            }
        }
    } catch (...) {
        return std::nullopt;
    }
    return std::nullopt;
}

void* FindModulePattern(const wchar_t* ModuleName, std::string_view Pattern) noexcept {
    HMODULE Mod = ::GetModuleHandleW(ModuleName);
    if (Mod == nullptr) {
        return nullptr;
    }
    const auto* Base = reinterpret_cast<const std::byte*>(Mod);
    const auto* Dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(Base);
    if (Dos->e_magic != IMAGE_DOS_SIGNATURE) {
        return nullptr;
    }
    const auto* Nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(Base + Dos->e_lfanew);
    if (Nt->Signature != IMAGE_NT_SIGNATURE) {
        return nullptr;
    }
    const std::span<const std::byte> Image(Base, Nt->OptionalHeader.SizeOfImage);
    const auto Offset = ScanPattern(Image, Pattern);
    if (!Offset.has_value()) {
        return nullptr;
    }
    return const_cast<std::byte*>(Base + *Offset);
}

} // namespace Smokes::Game
