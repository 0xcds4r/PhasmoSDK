// Minimal PE loader: maps a DLL into another process without LoadLibrary, so no
// loader notification fires and the module never appears in the PEB lists.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>

namespace {

struct PeInfo {
    IMAGE_NT_HEADERS64* nt = nullptr;
    IMAGE_SECTION_HEADER* sections = nullptr;
};

bool ReadFileBytes(const char* path, std::vector<unsigned char>* out) {
    std::FILE* file = std::fopen(path, "rb");
    if (file == nullptr) {
        return false;
    }
    std::fseek(file, 0, SEEK_END);
    const long size = std::ftell(file);
    std::fseek(file, 0, SEEK_SET);
    out->resize(static_cast<size_t>(size));
    const size_t read = std::fread(out->data(), 1, out->size(), file);
    std::fclose(file);
    return read == out->size();
}

struct RemoteModule {
    ULONGLONG base = 0;
    ULONGLONG size = 0;
};

// Reads the target's PEB loader list (no Toolhelp: it suspends the process).
bool FindRemoteModule(HANDLE process, const char* name, RemoteModule* out) {
    using NtQueryInformationProcessFn = LONG(WINAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    static auto query = reinterpret_cast<NtQueryInformationProcessFn>(
        GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationProcess"));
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
    if (query(process, 0, &info, sizeof(info), nullptr) != 0 || info.peb_base_address == nullptr) {
        return false;
    }
    struct ListEntry {
        ListEntry* forward;
        ListEntry* backward;
    };
    struct UnicodeString {
        USHORT length;
        USHORT maximum_length;
        PWSTR buffer;
    };
    struct ModuleEntry {
        ListEntry load_order;
        ListEntry memory_order;
        ListEntry init_order;
        ULONGLONG base;
        ULONGLONG entry_point;
        ULONG size;
        ULONG flags;
        USHORT load_count;
        USHORT tls_index;
        ListEntry hash_links;
        ULONG time_date_stamp;
        UnicodeString full_name;
        UnicodeString base_name;
    };
    BYTE peb[0x40] = {};
    if (!ReadProcessMemory(process, info.peb_base_address, peb, sizeof(peb), nullptr)) {
        return false;
    }
    const ULONGLONG ldr = *reinterpret_cast<ULONGLONG*>(peb + 0x18);
    if (ldr == 0) {
        return false;
    }
    // LDR_DATA_TABLE_ENTRY.InLoadOrderLinks is the first member; the list head
    // sits at PebLdrData + 0x10.
    ListEntry head = {};
    if (!ReadProcessMemory(process, reinterpret_cast<void*>(ldr + 0x10), &head, sizeof(head),
                           nullptr)) {
        return false;
    }
    ULONGLONG node = reinterpret_cast<ULONGLONG>(head.forward);
    for (int guard = 0; guard < 512 && node != ldr + 0x10; ++guard) {
        ModuleEntry entry = {};
        if (!ReadProcessMemory(process, reinterpret_cast<void*>(node), &entry, sizeof(entry),
                               nullptr)) {
            return false;
        }
        if (entry.base_name.buffer != nullptr && entry.base_name.length > 0) {
            wchar_t buffer[128] = {};
            const size_t bytes = entry.base_name.length < sizeof(buffer) - 2
                                     ? entry.base_name.length
                                     : sizeof(buffer) - 2;
            if (ReadProcessMemory(process, entry.base_name.buffer, buffer, bytes, nullptr)) {
                char narrow[128] = {};
                WideCharToMultiByte(CP_ACP, 0, buffer, -1, narrow, sizeof(narrow), nullptr, nullptr);
                if (_stricmp(narrow, name) == 0) {
                    out->base = entry.base;
                    out->size = entry.size;
                    return true;
                }
            }
        }
        node = reinterpret_cast<ULONGLONG>(entry.load_order.forward);
    }
    return false;
}

// Resolves an import to the address the *target* uses: export RVA from our own
// copy of the module plus the target's module base.
ULONGLONG ResolveExportFor(HANDLE process, const char* module_name, const char* function_name,
                           WORD ordinal) {
    char name[MAX_PATH] = {};
    std::snprintf(name, sizeof(name), "%s", module_name);
    const char* local_name = name;
    if (_strnicmp(name, "api-ms-win-crt", 14) == 0) {
        local_name = "ucrtbase.dll";
    }
    HMODULE local = GetModuleHandleA(local_name);
    if (local == nullptr) {
        local = LoadLibraryA(local_name);
    }
    if (local == nullptr) {
        return 0;
    }
    FARPROC function = function_name != nullptr && function_name[0] != '\0'
                           ? GetProcAddress(local, function_name)
                           : GetProcAddress(local, MAKEINTRESOURCEA(ordinal));
    if (function == nullptr) {
        return 0;
    }
    RemoteModule remote_module;
    if (!FindRemoteModule(process, local_name, &remote_module)) {
        return 0;
    }
    const ULONGLONG rva = reinterpret_cast<ULONGLONG>(function) -
                          reinterpret_cast<ULONGLONG>(local);
    return remote_module.base + rva;
}

bool ApplyRelocations(unsigned char* local, size_t image_size, ULONGLONG image_base,
                      ULONGLONG load_base) {
    if (image_base == load_base) {
        return true;
    }
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(local + reinterpret_cast<IMAGE_DOS_HEADER*>(local)->e_lfanew);
    const auto& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    if (directory.VirtualAddress == 0 || directory.Size == 0) {
        return true;
    }
    const LONG delta = static_cast<LONG>(load_base - image_base);
    auto* block = reinterpret_cast<IMAGE_BASE_RELOCATION*>(local + directory.VirtualAddress);
    auto* end = reinterpret_cast<unsigned char*>(block) + directory.Size;
    while (reinterpret_cast<unsigned char*>(block) < end && block->SizeOfBlock != 0) {
        const size_t count = (block->SizeOfBlock - sizeof(IMAGE_BASE_RELOCATION)) / sizeof(WORD);
        auto* entry = reinterpret_cast<WORD*>(block + 1);
        for (size_t i = 0; i < count; ++i) {
            const WORD value = entry[i];
            const int type = value >> 12;
            if (type != IMAGE_REL_BASED_DIR64 && type != IMAGE_REL_BASED_HIGHLOW) {
                continue;
            }
            auto* target = reinterpret_cast<ULONGLONG*>(local + block->VirtualAddress +
                                                       (value & 0x0FFF));
            if (type == IMAGE_REL_BASED_DIR64) {
                *target += static_cast<ULONGLONG>(delta);
            } else {
                *reinterpret_cast<DWORD*>(target) += static_cast<DWORD>(delta);
            }
        }
        block = reinterpret_cast<IMAGE_BASE_RELOCATION*>(reinterpret_cast<unsigned char*>(block) +
                                                         block->SizeOfBlock);
    }
    (void)image_size;
    return true;
}

void PatchImports(HANDLE process, unsigned char* local, ULONGLONG load_base) {
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(local);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(local + dos->e_lfanew);
    const auto& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (directory.VirtualAddress == 0) {
        return;
    }
    auto* descriptor = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(local + directory.VirtualAddress);
    for (; descriptor->Name != 0; ++descriptor) {
        const char* module_name = reinterpret_cast<const char*>(local + descriptor->Name);
        auto* thunk = reinterpret_cast<IMAGE_THUNK_DATA64*>(local + descriptor->FirstThunk);
        auto* name_thunk = descriptor->OriginalFirstThunk != 0
                               ? reinterpret_cast<IMAGE_THUNK_DATA64*>(local +
                                                                       descriptor->OriginalFirstThunk)
                               : thunk;
        for (; name_thunk->u1.AddressOfData != 0; ++thunk, ++name_thunk) {
            void* address = nullptr;
            if ((name_thunk->u1.Ordinal & IMAGE_ORDINAL_FLAG64) != 0) {
                address = reinterpret_cast<void*>(ResolveExportFor(
                    process, module_name, nullptr,
                    static_cast<WORD>(name_thunk->u1.Ordinal & 0xFFFF)));
            } else {
                auto* by_name = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(
                    local + name_thunk->u1.AddressOfData);
                address = reinterpret_cast<void*>(ResolveExportFor(
                    process, module_name, reinterpret_cast<const char*>(by_name->Name), 0));
            }
            // Same-base assumption across the prefix: the address resolved here
            // is the one the target uses as well.
            thunk->u1.Function = reinterpret_cast<ULONGLONG>(address);
        }
    }
}

}  // namespace

// Maps `dll_path` into `process`. Returns the remote base or nullptr.
void* ManualMap(HANDLE process, const char* dll_path, const char* log_prefix) {
    std::vector<unsigned char> image;
    if (!ReadFileBytes(dll_path, &image)) {
        std::fprintf(stderr, "%s: cannot read %s\n", log_prefix, dll_path);
        return nullptr;
    }
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(image.data());
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
        std::fprintf(stderr, "%s: not a PE file\n", log_prefix);
        return nullptr;
    }
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(image.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != 0x20B) {
        std::fprintf(stderr, "%s: not a PE32+ image\n", log_prefix);
        return nullptr;
    }

    const ULONGLONG image_base = nt->OptionalHeader.ImageBase;
    const SIZE_T image_size = nt->OptionalHeader.SizeOfImage;
    void* remote = VirtualAllocEx(process, reinterpret_cast<void*>(image_base), image_size,
                                  MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (remote == nullptr) {
        remote = VirtualAllocEx(process, nullptr, image_size, MEM_COMMIT | MEM_RESERVE,
                                PAGE_EXECUTE_READWRITE);
    }
    if (remote == nullptr) {
        std::fprintf(stderr, "%s: VirtualAllocEx failed (%lu)\n", log_prefix, GetLastError());
        return nullptr;
    }
    const ULONGLONG load_base = reinterpret_cast<ULONGLONG>(remote);

    ApplyRelocations(image.data(), image_size, image_base, load_base);
    PatchImports(process, image.data(), load_base);

    const SIZE_T headers = nt->OptionalHeader.SizeOfHeaders;
    if (!WriteProcessMemory(process, remote, image.data(), headers, nullptr)) {
        std::fprintf(stderr, "%s: writing headers failed\n", log_prefix);
        return nullptr;
    }
    auto* section = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        if (section[i].SizeOfRawData == 0) {
            continue;
        }
        if (!WriteProcessMemory(process,
                                static_cast<unsigned char*>(remote) + section[i].VirtualAddress,
                                image.data() + section[i].PointerToRawData,
                                section[i].SizeOfRawData, nullptr)) {
            std::fprintf(stderr, "%s: writing section %u failed\n", log_prefix, i);
            return nullptr;
        }
    }

    // DllMain(load_base, DLL_PROCESS_ATTACH, nullptr) through a small stub.
    unsigned char stub[] = {
        0x48, 0xB9, 0, 0, 0, 0, 0, 0, 0, 0,  // mov rcx, base
        0xBA, 0x01, 0x00, 0x00, 0x00,        // mov edx, 1
        0x45, 0x33, 0xC0,                    // xor r8d, r8d
        0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0,  // mov rax, entry
        0xFF, 0xD0,                          // call rax
        0xC3,                                // ret
    };
    const ULONGLONG entry = load_base + nt->OptionalHeader.AddressOfEntryPoint;
    std::memcpy(stub + 2, &load_base, sizeof(load_base));
    std::memcpy(stub + 18, &entry, sizeof(entry));

    void* stub_memory = VirtualAllocEx(process, nullptr, sizeof(stub), MEM_COMMIT | MEM_RESERVE,
                                       PAGE_EXECUTE_READWRITE);
    if (stub_memory == nullptr) {
        std::fprintf(stderr, "%s: stub allocation failed\n", log_prefix);
        return nullptr;
    }
    WriteProcessMemory(process, stub_memory, stub, sizeof(stub), nullptr);

    HANDLE thread = CreateRemoteThread(process, nullptr, 0,
                                       reinterpret_cast<LPTHREAD_START_ROUTINE>(stub_memory),
                                       nullptr, 0, nullptr);
    if (thread == nullptr) {
        // CreateRemoteThread must run in the target; fall back to calling it
        // locally is not possible, so report and leave the image mapped.
        std::fprintf(stderr, "%s: could not start DllMain thread\n", log_prefix);
        return nullptr;
    }
    WaitForSingleObject(thread, 15000);
    CloseHandle(thread);
    VirtualFreeEx(process, stub_memory, 0, MEM_RELEASE);
    return remote;
}

#else

void* ManualMap(void*, const char*, const char*) { return nullptr; }

#endif
