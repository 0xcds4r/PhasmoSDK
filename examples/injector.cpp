// Minimal DLL injector for the Proton build (runs inside the Wine prefix).
//
// Usage: phasmo-injector.exe [dll-path]
// Finds Phasmophobia.exe and calls LoadLibraryA in its address space.
#include <cstdio>
#include <cstring>

#if defined(_WIN32)
#include <windows.h>
#include <tlhelp32.h>

namespace {

DWORD FindProcessId(const char* name) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return 0;
    }
    PROCESSENTRY32 entry = {};
    entry.dwSize = sizeof(entry);
    DWORD pid = 0;
    if (Process32First(snapshot, &entry)) {
        do {
            if (_stricmp(entry.szExeFile, name) == 0) {
                pid = entry.th32ProcessID;
                break;
            }
        } while (Process32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return pid;
}

bool FileExists(const char* path) {
    const DWORD attributes = GetFileAttributesA(path);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

}  // namespace

int main(int argc, char** argv) {
    char dll[MAX_PATH] = "PhasmoSDKPlugin.dll";
    if (argc > 1) {
        std::snprintf(dll, sizeof(dll), "%s", argv[1]);
    }
    char full[MAX_PATH] = {};
    if (!FileExists(dll)) {
        if (GetFullPathNameA(dll, MAX_PATH, full, nullptr) > 0 && FileExists(full)) {
            std::snprintf(dll, sizeof(dll), "%s", full);
        } else {
            std::fprintf(stderr, "phasmo-injector: cannot find %s\n", dll);
            return 1;
        }
    }

    const DWORD pid = FindProcessId("Phasmophobia.exe");
    if (pid == 0) {
        std::fprintf(stderr, "phasmo-injector: Phasmophobia.exe is not running\n");
        return 2;
    }

    HANDLE process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                                     PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
                                 FALSE, pid);
    if (process == nullptr) {
        std::fprintf(stderr, "phasmo-injector: OpenProcess failed (%lu)\n", GetLastError());
        return 3;
    }

    const SIZE_T size = std::strlen(dll) + 1;
    void* remote = VirtualAllocEx(process, nullptr, size, MEM_COMMIT | MEM_RESERVE,
                                  PAGE_READWRITE);
    if (remote == nullptr) {
        std::fprintf(stderr, "phasmo-injector: VirtualAllocEx failed (%lu)\n", GetLastError());
        CloseHandle(process);
        return 4;
    }
    if (WriteProcessMemory(process, remote, dll, size, nullptr) == 0) {
        std::fprintf(stderr, "phasmo-injector: WriteProcessMemory failed (%lu)\n", GetLastError());
        CloseHandle(process);
        return 5;
    }

    HMODULE kernel32 = GetModuleHandleA("kernel32.dll");
    auto load_library = reinterpret_cast<LPTHREAD_START_ROUTINE>(
        GetProcAddress(kernel32, "LoadLibraryA"));
    HANDLE thread = CreateRemoteThread(process, nullptr, 0, load_library, remote, 0, nullptr);
    if (thread == nullptr) {
        std::fprintf(stderr, "phasmo-injector: CreateRemoteThread failed (%lu)\n", GetLastError());
        CloseHandle(process);
        return 6;
    }

    WaitForSingleObject(thread, 10000);
    DWORD module = 0;
    GetExitCodeThread(thread, &module);
    CloseHandle(thread);
    CloseHandle(process);

    if (module == 0) {
        std::fprintf(stderr, "phasmo-injector: LoadLibraryA returned NULL\n");
        return 7;
    }
    std::printf("phasmo-injector: injected %s into pid %lu (module %p)\n", dll, pid,
                reinterpret_cast<void*>(static_cast<uintptr_t>(module)));
    return 0;
}

#else

int main() {
    std::fprintf(stderr, "phasmo-injector: Windows only\n");
    return 1;
}

#endif
