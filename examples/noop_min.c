// Smallest possible injected DLL: no C runtime at all (built with -nostdlib),
// only kernel32 imports. If the game survives this but not the mingw-CRT build,
// the CRT initialisation under the loader lock is what breaks it.
#include <windows.h>

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID reserved) {
    (void)module;
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        HANDLE file = CreateFileA("C:\\users\\steamuser\\phasmosdk.log", FILE_APPEND_DATA,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE) {
            const char message[] = "noop-min: injected\r\n";
            DWORD written = 0;
            WriteFile(file, message, sizeof(message) - 1, &written, NULL);
            CloseHandle(file);
        }
    }
    return TRUE;
}
