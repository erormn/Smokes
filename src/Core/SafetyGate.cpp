#include "Core/SafetyGate.hpp"

#include <cwctype>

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

} // namespace Smokes::Core
