/*
 * injector.cpp
 * -----------------------------------------------------------------------------
 * Minimal same-bitness DLL injector.
 *
 * Why this exists: a 64-bit injector (e.g. 64-bit PowerShell) resolves the
 * 64-bit LoadLibraryA address and hands it to CreateRemoteThread of a 32-bit
 * target. The thread is created but cannot execute, so the DLL silently never
 * loads. This tool guarantees the injector's bitness matches the target's and
 * therefore uses a valid LoadLibraryA address in the remote address space.
 *
 * Usage: injector32.exe <pid> <absolute-dll-path>
 * Exit codes: 0 success, non-zero failure (message on stdout).
 * -----------------------------------------------------------------------------
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

constexpr int kOpenAccess = PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                            PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ;

bool isTarget32(HANDLE process) {
    BOOL wow64 = FALSE;
    IsWow64Process(process, &wow64);
    return wow64 == TRUE;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::printf("usage: %s <pid> <dll-path>\n", argv[0]);
        return 2;
    }

    const DWORD pid = static_cast<DWORD>(std::strtoul(argv[1], nullptr, 0));
    const char* dllPath = argv[2];

#ifdef _WIN64
    const bool injector32 = false;
#else
    const bool injector32 = true;
#endif

    if (GetFileAttributesA(dllPath) == INVALID_FILE_ATTRIBUTES) {
        std::printf("DLL not found: %s\n", dllPath);
        return 3;
    }

    HANDLE process = OpenProcess(kOpenAccess, FALSE, pid);
    if (process == nullptr) {
        std::printf("OpenProcess(%lu) failed: %lu\n", pid, GetLastError());
        return 4;
    }

    const bool target32 = isTarget32(process);
    if (target32 != injector32) {
        std::printf("Architecture mismatch: injector is %s, target is %s.\n",
                    injector32 ? "x86" : "x64", target32 ? "x86" : "x64");
        CloseHandle(process);
        return 5;
    }
    std::printf("Target PID %lu is %s; injector is %s.\n", pid,
                target32 ? "x86" : "x64", injector32 ? "x86" : "x64");

    const SIZE_T pathLen = std::strlen(dllPath) + 1;
    void* remotePath = VirtualAllocEx(process, nullptr, pathLen,
                                      MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (remotePath == nullptr) {
        std::printf("VirtualAllocEx failed: %lu\n", GetLastError());
        CloseHandle(process);
        return 6;
    }

    if (!WriteProcessMemory(process, remotePath, dllPath, pathLen, nullptr)) {
        std::printf("WriteProcessMemory failed: %lu\n", GetLastError());
        VirtualFreeEx(process, remotePath, 0, MEM_RELEASE);
        CloseHandle(process);
        return 7;
    }

    HMODULE kernel32 = GetModuleHandleA("kernel32.dll");
    auto loadLibrary = reinterpret_cast<LPTHREAD_START_ROUTINE>(
        GetProcAddress(kernel32, "LoadLibraryA"));
    if (loadLibrary == nullptr) {
        std::printf("Could not resolve LoadLibraryA.\n");
        VirtualFreeEx(process, remotePath, 0, MEM_RELEASE);
        CloseHandle(process);
        return 8;
    }

    DWORD threadId = 0;
    HANDLE thread = CreateRemoteThread(process, nullptr, 0, loadLibrary,
                                       remotePath, 0, &threadId);
    if (thread == nullptr) {
        std::printf("CreateRemoteThread failed: %lu\n", GetLastError());
        VirtualFreeEx(process, remotePath, 0, MEM_RELEASE);
        CloseHandle(process);
        return 9;
    }

    int result = 0;
    const DWORD wait = WaitForSingleObject(thread, 20000);
    DWORD remoteResult = 0;
    GetExitCodeThread(thread, &remoteResult);

    if (wait == WAIT_TIMEOUT) {
        std::printf("Remote LoadLibrary timed out.\n");
        result = 10;
    } else if (remoteResult == 0) {
        std::printf("LoadLibraryA failed inside the target (DLL not loaded). "
                    "Check that all DLL dependencies resolve in the game folder.\n");
        result = 11;
    } else {
        std::printf("Injected: remote thread %lu, LoadLibraryA -> 0x%08lX\n",
                    threadId, static_cast<unsigned long>(remoteResult));
    }

    CloseHandle(thread);
    VirtualFreeEx(process, remotePath, 0, MEM_RELEASE);
    CloseHandle(process);
    return result;
}
