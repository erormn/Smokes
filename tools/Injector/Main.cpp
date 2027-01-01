#include "Core/SafetyGate.hpp"

#include <cstdio>
#include <filesystem>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <TlHelp32.h>

namespace {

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
    const std::filesystem::path DllPath =
        (Argc >= 2) ? std::filesystem::absolute(Argv[1])
                    : std::filesystem::absolute("Smokes.dll");

    if (!std::filesystem::exists(DllPath)) {
        std::fprintf(stderr, "[SmokesInjector] DLL not found: %s\n", DllPath.string().c_str());
        return 1;
    }

    const DWORD Pid = FindProcessId(L"cs2.exe");
    if (Pid == 0) {
        std::fprintf(stderr, "[SmokesInjector] cs2.exe not running (launch with -insecure).\n");
        return 1;
    }

    HANDLE Proc = ::OpenProcess(
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
            PROCESS_VM_WRITE | PROCESS_VM_READ,
        FALSE,
        Pid);
    if (Proc == nullptr) {
        std::fprintf(stderr, "[SmokesInjector] Failed to open cs2.exe (error %lu).\n", ::GetLastError());
        return 1;
    }

    const std::string PathStr = DllPath.string();
    const std::size_t AllocSize = PathStr.size() + 1;
    void* RemoteMem = ::VirtualAllocEx(
        Proc, nullptr, AllocSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (RemoteMem == nullptr) {
        ::CloseHandle(Proc);
        return 1;
    }

    ::WriteProcessMemory(Proc, RemoteMem, PathStr.c_str(), AllocSize, nullptr);
    auto* LoadLib = reinterpret_cast<LPTHREAD_START_ROUTINE>(
        ::GetProcAddress(::GetModuleHandleW(L"kernel32.dll"), "LoadLibraryA"));
    HANDLE Thread = ::CreateRemoteThread(Proc, nullptr, 0, LoadLib, RemoteMem, 0, nullptr);
    if (Thread != nullptr) {
        ::WaitForSingleObject(Thread, 5000);
        ::CloseHandle(Thread);
    }

    ::VirtualFreeEx(Proc, RemoteMem, 0, MEM_RELEASE);
    ::CloseHandle(Proc);
    std::printf("[SmokesInjector] Injected %s into cs2.exe (PID %lu).\n", PathStr.c_str(), Pid);
    return 0;
}
