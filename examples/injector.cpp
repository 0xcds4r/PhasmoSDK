// Minimal DLL injector for the Proton build (runs inside the Wine prefix).
//
// Usage: phasmo-injector.exe [dll-path]
// Finds Phasmophobia.exe and calls LoadLibraryA in its address space, then
// unlinks the module from the loader lists so it does not show up in the
// process' module enumeration.
#include <cstdio>
#include <cstring>

#if defined(_WIN32)
#include <windows.h>
#include <tlhelp32.h>

#pragma comment(lib, "ntdll.lib")

namespace {

// Proton swallows the injector's stdio, so progress goes to a file next to the
// plugin log.
void LogLine(const char* format, ...) {
    char path[MAX_PATH] = {};
    if (GetEnvironmentVariableA("USERPROFILE", path, MAX_PATH) == 0) {
        std::snprintf(path, sizeof(path), "C:\\phasmo-injector.log");
    } else {
        std::snprintf(path + std::strlen(path), sizeof(path) - std::strlen(path),
                      "\\phasmo-injector.log");
    }
    std::FILE* file = std::fopen(path, "a");
    if (file == nullptr) {
        return;
    }
    std::fprintf(file, "[%lu] ", GetTickCount());
    va_list args;
    va_start(args, format);
    std::vfprintf(file, format, args);
    va_end(args);
    std::fprintf(file, "\n");
    std::fclose(file);
}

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

// --- PE loader list unlinking -------------------------------------------
//
// The PEB keeps three linked lists of loaded modules; every module enumeration
// (EnumProcessModules, Toolhelp, GetModuleHandleEx by name) walks them. Taking
// our entry out hides the DLL while its code, imports and TLS stay intact.

struct UnicodeString {
    USHORT length;
    USHORT maximum_length;
    PWSTR buffer;
};

struct ListEntry {
    ListEntry* forward;
    ListEntry* backward;
};

struct LoaderDataTableEntry {
    ListEntry load_order;           // InLoadOrderLinks
    ListEntry memory_order;         // InMemoryOrderLinks
    ListEntry init_order;           // InInitializationOrderLinks
    void* dll_base;
    void* entry_point;
    ULONG size_of_image;
    ULONG flags;
    USHORT load_count;
    USHORT tls_index;
    ListEntry hash_links;
    ULONG time_date_stamp;
    UnicodeString full_dll_name;
    UnicodeString base_dll_name;
};

struct PebLdrData {
    ULONG length;
    ULONG initialized;
    PVOID ss_handle;
    ListEntry in_load_order_module_list;
    ListEntry in_memory_order_module_list;
    ListEntry in_init_order_module_list;
};

struct Peb {
    BYTE inherited_address_space;
    BYTE read_image_file_exec_options;
    BYTE being_debugged;
    BYTE bit_field;
    void* mutant;              // 0x08
    void* image_base;          // 0x10
    void* ldr;                 // 0x18
    void* process_parameters;
    void* subsystem_data;
    void* process_heap;
    void* fast_peb_lock;
    PVOID atl_thunk_slist_ptr;
    PVOID ifeo_key;
    ULONG process_id;
};

// Reads `size` bytes at `remote_address` in `process`.
bool ReadRemote(HANDLE process, const void* remote_address, void* buffer, SIZE_T size) {
    SIZE_T read = 0;
    return ReadProcessMemory(process, remote_address, buffer, size, &read) != 0 && read == size;
}

bool WriteRemote(HANDLE process, void* remote_address, const void* buffer, SIZE_T size) {
    SIZE_T written = 0;
    return WriteProcessMemory(process, remote_address, buffer, size, &written) != 0 &&
           written == size;
}

void Unlink(ListEntry* entry) {
    entry->backward->forward = entry->forward;
    entry->forward->backward = entry->backward;
    entry->forward = entry->backward = entry;
}

// Writes the two neighbour links around a remote list node so that the node is
// no longer reachable from the list head.
bool UnlinkRemoteNode(HANDLE process, const ListEntry& node) {
    const void* forward_target = node.forward;
    const void* backward_target = node.backward;
    auto* forward_slot = reinterpret_cast<BYTE*>(node.backward) + offsetof(ListEntry, forward);
    auto* backward_slot = reinterpret_cast<BYTE*>(node.forward) + offsetof(ListEntry, backward);
    return WriteRemote(process, forward_slot, &forward_target, sizeof(void*)) &&
           WriteRemote(process, backward_slot, &backward_target, sizeof(void*));
}

// Removes `module_base` from the loader lists of `process`. Returns true when
// the entry was found.
bool UnlinkModule(HANDLE process, void* module_base) {
    // PEB address of a foreign process: ask ntdll.
    using NtQueryInformationProcessFn = LONG(WINAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    if (ntdll == nullptr) {
        return false;
    }
    auto query = reinterpret_cast<NtQueryInformationProcessFn>(
        GetProcAddress(ntdll, "NtQueryInformationProcess"));
    if (query == nullptr) {
        return false;
    }

    struct ProcessBasicInformation {
        LONG exit_status;
        PVOID peb_base_address;
        ULONG_PTR affinity_mask;
        LONG base_priority;
        ULONG_PTR unique_process_id;
        ULONG_PTR inherited_from_unique_process_id;
    } info = {};
    if (query(process, 0 /* ProcessBasicInformation */, &info, sizeof(info), nullptr) != 0 ||
        info.peb_base_address == nullptr) {
        return false;
    }

    Peb peb = {};
    if (!ReadRemote(process, info.peb_base_address, &peb, sizeof(peb)) || peb.ldr == nullptr) {
        return false;
    }

    auto* head = reinterpret_cast<ListEntry*>(
        reinterpret_cast<BYTE*>(peb.ldr) + offsetof(PebLdrData, in_load_order_module_list));
    ListEntry start = {};
    if (!ReadRemote(process, head, &start, sizeof(start))) {
        return false;
    }

    ListEntry* node_address = start.forward;
    for (int guard = 0; guard < 4096 && node_address != head; ++guard) {
        // InLoadOrderLinks is the first member, so the entry starts at the node.
        LoaderDataTableEntry entry = {};
        if (!ReadRemote(process, node_address, &entry, sizeof(entry))) {
            return false;
        }
        if (entry.dll_base == module_base) {
            bool ok = UnlinkRemoteNode(process, entry.load_order) &&
                      UnlinkRemoteNode(process, entry.memory_order) &&
                      UnlinkRemoteNode(process, entry.init_order);

            // Drop the identity of the module as well: a scanner that reaches
            // the entry any other way still finds no base address or name.
            entry.dll_base = nullptr;
            entry.entry_point = nullptr;
            entry.size_of_image = 0;
            ok = WriteRemote(process, node_address, &entry, sizeof(entry)) && ok;

            auto wipe = [&](const UnicodeString& name) {
                if (name.buffer == nullptr || name.length == 0) {
                    return true;
                }
                BYTE zeros[520] = {};
                const SIZE_T bytes = name.length < sizeof(zeros) ? name.length : sizeof(zeros);
                return WriteRemote(process, name.buffer, zeros, bytes);
            };
            ok = wipe(entry.base_dll_name) && wipe(entry.full_dll_name) && ok;
            return ok;
        }
        node_address = entry.load_order.forward;
    }
    return false;
}

// Base address of a module inside the target (through its own module list).
void* TargetModuleBase(DWORD pid, const char* module_name) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return nullptr;
    }
    MODULEENTRY32 entry = {};
    entry.dwSize = sizeof(entry);
    void* base = nullptr;
    if (Module32First(snapshot, &entry)) {
        do {
            if (_stricmp(entry.szModule, module_name) == 0) {
                base = entry.modBaseAddr;
                break;
            }
        } while (Module32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return base;
}

// Address of an exported function as the *target* sees it. ASLR gives every
// process its own kernel32 base, so the injector's own pointer is worthless
// inside the game.
void* TargetExport(DWORD pid, const char* module_name, const char* export_name) {
    HMODULE local = GetModuleHandleA(module_name);
    if (local == nullptr) {
        return nullptr;
    }
    const BYTE* local_export = reinterpret_cast<const BYTE*>(
        GetProcAddress(local, export_name));
    if (local_export == nullptr) {
        return nullptr;
    }
    const BYTE* local_base = reinterpret_cast<const BYTE*>(local);
    void* target_base = TargetModuleBase(pid, module_name);
    if (target_base == nullptr) {
        return nullptr;
    }
    return static_cast<BYTE*>(target_base) + (local_export - local_base);
}

bool IsModuleVisibleInTarget(DWORD pid, const char* dll_path) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return false;
    }
    MODULEENTRY32 entry = {};
    entry.dwSize = sizeof(entry);
    const char* base = std::strrchr(dll_path, '\\');
    base = base != nullptr ? base + 1 : dll_path;
    bool found = false;
    if (Module32First(snapshot, &entry)) {
        do {
            if (_stricmp(entry.szModule, base) == 0) {
                found = true;
                break;
            }
        } while (Module32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
}

}  // namespace

int main(int argc, char** argv) {
    // The injector's stdout is a pipe when launched from the launcher script,
    // which buffers everything until exit. A hung injector must still explain
    // where it hung.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    LogLine("start, dll=%s", argc > 1 ? argv[1] : "(default)");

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

    DWORD module = 0;
    LogLine("resolving LoadLibraryA in the target");
    void* load_library = TargetExport(pid, "kernel32.dll", "LoadLibraryA");
    if (load_library == nullptr) {
        std::fprintf(stderr, "phasmo-injector: cannot resolve LoadLibraryA in the target\n");
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        CloseHandle(process);
        return 6;
    }

    // Thread hijacking: queue the LoadLibrary call as an APC on every thread of
    // the game instead of spawning a new one. A remote thread is the first
    // thing any process-level scanner looks at. Threads only run APCs when
    // they enter an alertable wait, so this falls back to CreateRemoteThread
    // when nothing has fired in a few seconds.
    // APCs are opt-in. Queueing LoadLibraryA on every game thread deadlocks the
    // loader when one of them is mid-operation (audio, networking, asset
    // streaming): the contract then sits at 0% and audio dies. A single remote
    // thread is the safe default.
    char apc_env[8] = {};
    const bool want_apc = GetEnvironmentVariableA("PHASMO_APC", apc_env, sizeof(apc_env)) > 0 &&
                          apc_env[0] == '1';
    bool apc_queued = false;
    if (want_apc) {
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snapshot != INVALID_HANDLE_VALUE) {
            THREADENTRY32 entry = {};
            entry.dwSize = sizeof(entry);
            if (Thread32First(snapshot, &entry)) {
                do {
                    if (entry.th32OwnerProcessID != pid) {
                        continue;
                    }
                    HANDLE thread = OpenThread(THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME |
                                                   THREAD_QUERY_INFORMATION,
                                               FALSE, entry.th32ThreadID);
                    if (thread == nullptr) {
                        continue;
                    }
                    if (QueueUserAPC(reinterpret_cast<PAPCFUNC>(load_library), thread,
                                     reinterpret_cast<ULONG_PTR>(remote)) != 0) {
                        apc_queued = true;
                    }
                    CloseHandle(thread);
                } while (Thread32Next(snapshot, &entry));
            }
            CloseHandle(snapshot);
        }
    }

    LogLine("APC queued: %s", apc_queued ? "yes" : "no");
    if (apc_queued) {
        const char* file = std::strrchr(dll, '\\');
        file = file != nullptr ? file + 1 : dll;
        for (int attempt = 0; attempt < 50; ++attempt) {
            Sleep(100);
            void* base = TargetModuleBase(pid, file);
            if (base != nullptr) {
                module = static_cast<DWORD>(reinterpret_cast<uintptr_t>(base));
                break;
            }
        }
    }

    if (module == 0) {
        LogLine("APC did not fire, falling back to a remote thread");
        HANDLE thread = CreateRemoteThread(process, nullptr, 0,
                                           reinterpret_cast<LPTHREAD_START_ROUTINE>(load_library),
                                           remote, 0, nullptr);
        if (thread == nullptr) {
            std::fprintf(stderr, "phasmo-injector: CreateRemoteThread failed (%lu)\n",
                         GetLastError());
            VirtualFreeEx(process, remote, 0, MEM_RELEASE);
            CloseHandle(process);
            return 6;
        }
        WaitForSingleObject(thread, 15000);
        GetExitCodeThread(thread, &module);
        CloseHandle(thread);
    } else {
        LogLine("loaded through a game thread (APC)");
    }

    if (module == 0) {
        std::fprintf(stderr, "phasmo-injector: LoadLibraryA returned NULL\n");
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        CloseHandle(process);
        return 7;
    }

    LogLine("module base %p", reinterpret_cast<void*>(static_cast<uintptr_t>(module)));
    // Unlinking is opt-in: zeroing DllBase/names in the loader entry leaves the
    // hash-table entry pointing at a corrupted record, and the next LoadLibrary
    // inside the game (audio, networking) then stalls or crashes. Verified: a
    // no-op DLL injected with unlinking disabled never broke the game.
    char hidden_env[8] = {};
    const bool want_unlink = GetEnvironmentVariableA("PHASMO_UNLINK", hidden_env,
                                                     sizeof(hidden_env)) > 0 &&
                             hidden_env[0] == '1';
    const bool hidden = want_unlink && UnlinkModule(process, reinterpret_cast<void*>(module));
    VirtualFreeEx(process, remote, 0, MEM_RELEASE);

    LogLine("injected into pid %lu, loader entry unlinked: %s", pid, hidden ? "yes" : "no");
    if (hidden) {
        // Verify through the target's own module list (Toolhelp walks the PEB).
        LogLine("still visible in module list: %s",
                IsModuleVisibleInTarget(pid, dll) ? "yes (problem)" : "no");
    }

    CloseHandle(process);
    return 0;
}

#else

int main() {
    std::fprintf(stderr, "phasmo-injector: Windows only\n");
    return 1;
}

#endif
