// Minimal injected DLL: logs once and does nothing else. Used to tell whether
// the game reacts to the injection itself (module list, tamper check) rather
// than to anything the plugin does.
#include <cstdio>
#include <string>
#include <windows.h>

static void AppendLog(const char* text) {
    char path[MAX_PATH] = {};
    if (GetEnvironmentVariableA("USERPROFILE", path, MAX_PATH) == 0) {
        return;
    }
    std::string file = std::string(path) + "\\phasmosdk.log";
    std::FILE* handle = std::fopen(file.c_str(), "a");
    if (handle == nullptr) {
        return;
    }
    std::fprintf(handle, "[%lu] noop: %s\n", GetTickCount(), text);
    std::fclose(handle);
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        AppendLog("injected");
    }
    return TRUE;
}
