#include "Core/SafetyGate.hpp"

#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

#include <TlHelp32.h>
#include <winternl.h>

namespace {

using NtQueryInformationProcessFn = NTSTATUS(NTAPI*)(HANDLE ProcessHandle,
                                                     ULONG ProcessInformationClass,
                                                     PVOID ProcessInformation,
                                                     ULONG ProcessInformationLength,
                                                     PULONG ReturnLength);

constexpr ULONG kProcessCommandLineInformation = 60;

[[nodiscard]] std::optional<std::wstring> QueryProcessCommandLine(HANDLE Proc) noexcept {
    HMODULE Ntdll = ::GetModuleHandleW(L"ntdll.dll");
    if (Ntdll == nullptr) {
        return std::nullopt;
    }
    auto* NtQuery = reinterpret_cast<NtQueryInformationProcessFn>(
        ::GetProcAddress(Ntdll, "NtQueryInformationProcess"));
    if (NtQuery == nullptr) {
        return std::nullopt;
    }

    ULONG Needed = 0;
    NtQuery(Proc, kProcessCommandLineInformation, nullptr, 0, &Needed);
    if (Needed < sizeof(UNICODE_STRING)) {
        return std::nullopt;
    }

    std::vector<std::byte> Buffer(Needed);
    if (NtQuery(Proc, kProcessCommandLineInformation, Buffer.data(), Needed, &Needed) != 0) {
        return std::nullopt;
    }
    const auto* Us = reinterpret_cast<const UNICODE_STRING*>(Buffer.data());
    if (Us->Buffer == nullptr || Us->Length == 0) {
        return std::nullopt;
    }
    return std::wstring(Us->Buffer, Us->Length / sizeof(wchar_t));
}

[[nodiscard]] DWORD FindProcessId(const wchar_t* ProcessName) noexcept {
    HANDLE Snap = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (Snap == INVALID_HANDLE_VALUE) {
        return 0;
    }
    PROCESSENTRY32W Entry{};
    Entry.dwSize = sizeof(Entry);
    DWORD Pid = 0;
    if (::Process32FirstW(Snap, &Entry)) {
        do {
            if (::_wcsicmp(Entry.szExeFile, ProcessName) == 0) {
                Pid = Entry.th32ProcessID;
                break;
            }
        } while (::Process32NextW(Snap, &Entry));
    }
    ::CloseHandle(Snap);
    return Pid;
}

} // namespace

int wmain(int Argc, wchar_t* Argv[]) {
    const std::filesystem::path DllPath = (Argc >= 2) ? std::filesystem::absolute(Argv[1])
                                                      : std::filesystem::absolute("SmokeFish.dll");

    if (!std::filesystem::exists(DllPath)) {
        std::fprintf(stderr, "[SmokeFishInjector] DLL not found: %s\n", DllPath.string().c_str());
        return 1;
    }

    const DWORD Pid = FindProcessId(L"cs2.exe");
    if (Pid == 0) {
        std::fprintf(stderr, "[SmokeFishInjector] cs2.exe not running (launch with -insecure).\n");
        return 1;
    }

    HANDLE Proc = ::OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_LIMITED_INFORMATION |
                                    PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
                                FALSE, Pid);
    if (Proc == nullptr) {
        std::fprintf(stderr, "[SmokeFishInjector] Failed to open cs2.exe (error %lu).\n",
                     ::GetLastError());
        return 1;
    }

    const auto CmdLine = QueryProcessCommandLine(Proc);
    if (!CmdLine.has_value() || !Smokes::Core::HasInsecureFlag(*CmdLine)) {
        std::fprintf(
            stderr,
            "[SmokeFishInjector] Refusing to inject: cs2.exe was not launched with -insecure.\n");
        ::CloseHandle(Proc);
        return 1;
    }

    // Shadow-copy the DLL to %TEMP% so cs2.exe never locks the build output SmokeFish.dll.
    std::error_code FsEc;
    const std::filesystem::path TempDir = std::filesystem::temp_directory_path(FsEc);
    if (FsEc || TempDir.empty()) {
        ::CloseHandle(Proc);
        return 1;
    }
    for (const auto& Entry : std::filesystem::directory_iterator(TempDir, FsEc)) {
        const auto Name = Entry.path().filename().wstring();
        if (Name.rfind(L"SmokeFish_", 0) == 0 && Entry.path().extension() == L".dll") {
            std::filesystem::remove(Entry.path(), FsEc);
        }
    }
    const std::filesystem::path ShadowPath =
        TempDir / (L"SmokeFish_" + std::to_wstring(::GetTickCount64()) + L".dll");
    std::filesystem::copy_file(DllPath, ShadowPath,
                               std::filesystem::copy_options::overwrite_existing, FsEc);
    if (FsEc) {
        std::fprintf(stderr, "[SmokeFishInjector] Failed to shadow-copy DLL: %s\n",
                     FsEc.message().c_str());
        ::CloseHandle(Proc);
        return 1;
    }
    if (std::FILE* Meta = nullptr;
        ::fopen_s(&Meta, (TempDir / "smokefish_origin.txt").string().c_str(), "wb") == 0 &&
        Meta != nullptr) {
        const std::string OriginDir = DllPath.parent_path().string();
        (void)std::fwrite(OriginDir.data(), 1, OriginDir.size(), Meta);
        std::fclose(Meta);
    }

    const std::wstring PathW = ShadowPath.wstring();
    const std::size_t AllocSize = (PathW.size() + 1) * sizeof(wchar_t);
    void* RemoteMem =
        ::VirtualAllocEx(Proc, nullptr, AllocSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (RemoteMem == nullptr) {
        ::CloseHandle(Proc);
        return 1;
    }

    if (::WriteProcessMemory(Proc, RemoteMem, PathW.c_str(), AllocSize, nullptr) == 0) {
        ::VirtualFreeEx(Proc, RemoteMem, 0, MEM_RELEASE);
        ::CloseHandle(Proc);
        return 1;
    }

    HMODULE Kernel32 = ::GetModuleHandleW(L"kernel32.dll");
    auto* LoadLib =
        (Kernel32 != nullptr)
            ? reinterpret_cast<LPTHREAD_START_ROUTINE>(::GetProcAddress(Kernel32, "LoadLibraryW"))
            : nullptr;
    if (LoadLib == nullptr) {
        ::VirtualFreeEx(Proc, RemoteMem, 0, MEM_RELEASE);
        ::CloseHandle(Proc);
        return 1;
    }

    HANDLE Thread = ::CreateRemoteThread(Proc, nullptr, 0, LoadLib, RemoteMem, 0, nullptr);
    if (Thread == nullptr) {
        std::fprintf(stderr, "[SmokeFishInjector] CreateRemoteThread failed (error %lu).\n",
                     ::GetLastError());
        ::VirtualFreeEx(Proc, RemoteMem, 0, MEM_RELEASE);
        ::CloseHandle(Proc);
        return 1;
    }

    const DWORD WaitRes = ::WaitForSingleObject(Thread, 5000);
    ::CloseHandle(Thread);
    if (WaitRes == WAIT_OBJECT_0) {
        ::VirtualFreeEx(Proc, RemoteMem, 0, MEM_RELEASE);
    }
    ::CloseHandle(Proc);
    std::printf("[SmokeFishInjector] Injected %s into cs2.exe (PID %lu).\n",
                DllPath.string().c_str(), Pid);
    return 0;
}
