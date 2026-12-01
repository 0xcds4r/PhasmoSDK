#include "platform/Hook.h"

#if defined(_WIN32)
#include <windows.h>
#include <cstring>
#endif

namespace pha::platform {

bool InstallTrampolineFreeHook(void* target, void* detour) {
#if defined(_WIN32)
    if (target == nullptr || detour == nullptr) {
        return false;
    }

    // mov rax, imm64 ; jmp rax  (12 bytes)
    unsigned char patch[12] = {0x48, 0xB8};
    std::memcpy(patch + 2, &detour, sizeof(void*));
    patch[10] = 0xFF;
    patch[11] = 0xE0;

    DWORD old_protection = 0;
    if (VirtualProtect(target, sizeof(patch), PAGE_EXECUTE_READWRITE, &old_protection) == 0) {
        return false;
    }
    std::memcpy(target, patch, sizeof(patch));
    FlushInstructionCache(GetCurrentProcess(), target, sizeof(patch));
    DWORD ignored = 0;
    VirtualProtect(target, sizeof(patch), old_protection, &ignored);
    return true;
#else
    (void)target;
    (void)detour;
    return false;
#endif
}

}  // namespace pha::platform
