#include "Core/SafetyGate.hpp"

#include <cwctype>
#include <filesystem>
#include <fstream>
#include <sstream>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace Smokes::Core {

namespace {

[[nodiscard]] bool EqualsIgnoreCase(std::wstring_view A, std::wstring_view B) noexcept {
    if (A.size() != B.size()) {
        return false;
    }
    for (std::size_t I = 0; I < A.size(); ++I) {
        if (std::towlower(A[I]) != std::towlower(B[I])) {
            return false;
        }
    }
    return true;
}

} // namespace

bool HasInsecureFlag(std::wstring_view CommandLine) noexcept {
    std::size_t Pos = 0;
    while (Pos < CommandLine.size()) {
        while (Pos < CommandLine.size() && std::iswspace(CommandLine[Pos]) != 0) {
            ++Pos;
        }
        if (Pos >= CommandLine.size()) {
            break;
        }

        std::size_t Start = Pos;
        if (CommandLine[Pos] == L'"') {
            ++Pos;
            Start = Pos;
            while (Pos < CommandLine.size() && CommandLine[Pos] != L'"') {
                ++Pos;
            }
            const auto Token = CommandLine.substr(Start, Pos - Start);
            if (Pos < CommandLine.size()) {
                ++Pos;
            }
            const bool AtBoundary =
                (Pos >= CommandLine.size() || std::iswspace(CommandLine[Pos]) != 0);
            if (AtBoundary && EqualsIgnoreCase(Token, L"-insecure")) {
                return true;
            }
            while (Pos < CommandLine.size() && std::iswspace(CommandLine[Pos]) == 0) {
                ++Pos;
            }
        } else {
            while (Pos < CommandLine.size() && std::iswspace(CommandLine[Pos]) == 0) {
                ++Pos;
            }
            const auto Token = CommandLine.substr(Start, Pos - Start);
            if (EqualsIgnoreCase(Token, L"-insecure")) {
                return true;
            }
        }
    }
    return false;
}

bool IsSafeEnvironment() noexcept {
    const wchar_t* Cmd = ::GetCommandLineW();
    if (Cmd == nullptr) {
        return false;
    }
    return HasInsecureFlag(Cmd);
}

std::optional<std::string> ParseSteamInfValue(std::string_view Content, std::string_view Key) {
    std::size_t Pos = 0;
    while (Pos < Content.size()) {
        std::size_t End = Content.find('\n', Pos);
        if (End == std::string_view::npos) {
            End = Content.size();
        }
        std::string_view Line = Content.substr(Pos, End - Pos);
        if (!Line.empty() && Line.back() == '\r') {
            Line.remove_suffix(1);
        }
        if (Line.size() > Key.size() && Line.substr(0, Key.size()) == Key &&
            Line[Key.size()] == '=') {
            return std::string(Line.substr(Key.size() + 1));
        }
        Pos = (End < Content.size()) ? (End + 1) : End;
    }
    return std::nullopt;
}

std::optional<std::string> ReadCs2ClientVersion() {
    wchar_t ExeBuf[MAX_PATH]{};
    const DWORD Len = ::GetModuleFileNameW(nullptr, ExeBuf, MAX_PATH);
    if (Len == 0 || Len >= MAX_PATH) {
        return std::nullopt;
    }
    // cs2.exe sits at <root>/game/bin/win64/cs2.exe -> steam.inf is at <root>/game/csgo/steam.inf
    const std::filesystem::path SteamInf =
        std::filesystem::path(ExeBuf).parent_path().parent_path().parent_path() / L"csgo" /
        L"steam.inf";
    std::ifstream In(SteamInf);
    if (!In) {
        return std::nullopt;
    }
    std::ostringstream Ss;
    Ss << In.rdbuf();
    return ParseSteamInfValue(Ss.str(), "ClientVersion");
}

} // namespace Smokes::Core
