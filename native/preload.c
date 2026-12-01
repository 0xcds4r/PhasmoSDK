// Preloaded into the game process from the Linux side.
//
// Proton runs Phasmophobia as an ordinary Linux process, and the Windows
// loader (and therefore the game) knows nothing about a library that was
// mapped by ld.so before the process started: no PE module, no PEB entry, no
// LoadLibrary call, no remote thread. It is the quietest way to get code into
// the process.
//
// Build:  cc -shared -fPIC -O2 -o libphasmosdk_preload.so preload.c -ldl
// Use:    Steam -> Phasmophobia -> Properties -> Launch options:
//         LD_PRELOAD=/path/libphasmosdk_preload.so %command%
//
// The constructor only proves the load and locates GameAssembly.dll in this
// address space; the same address space is what /proc/<pid>/mem exposes to the
// external reader, so nothing here needs Wine APIs.

#define _GNU_SOURCE
#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void append_log(const char *fmt, ...) {
    FILE *file = fopen("/tmp/phasmosdk-preload.log", "a");
    if (file == NULL) {
        return;
    }
    va_list args;
    va_start(args, fmt);
    vfprintf(file, fmt, args);
    va_end(args);
    fputc('\n', file);
    fclose(file);
}

static void describe_self(void) {
    char line[512];
    char gameassembly[512] = "";
    char metadata[512] = "";
    FILE *maps = fopen("/proc/self/maps", "r");
    if (maps == NULL) {
        return;
    }
    while (fgets(line, sizeof(line), maps) != NULL) {
        if (gameassembly[0] == 0 && strstr(line, "GameAssembly.dll") != NULL) {
            strncpy(gameassembly, line, sizeof(gameassembly) - 1);
        }
        if (metadata[0] == 0 && strstr(line, "global-metadata.dat") != NULL) {
            strncpy(metadata, line, sizeof(metadata) - 1);
        }
    }
    fclose(maps);

    append_log("preload: pid %d, game assembly: %s", (int)getpid(),
               gameassembly[0] ? gameassembly : "not mapped yet");
    append_log("preload: metadata: %s", metadata[0] ? metadata : "not mapped yet");
}

// Proton starts dozens of helper processes (wineserver, services.exe, ...),
// all of which inherit LD_PRELOAD. Only the game itself matters.
static int is_game_process(void) {
    FILE *file = fopen("/proc/self/cmdline", "r");
    if (file == NULL) {
        return 0;
    }
    char buffer[4096] = "";
    size_t read = fread(buffer, 1, sizeof(buffer) - 1, file);
    fclose(file);
    buffer[read] = '\0';
    for (size_t i = 0; i + 1 < read; ++i) {
        if (buffer[i] == '\0') {
            buffer[i] = ' ';
        }
    }
    return strstr(buffer, "Phasmophobia.exe") != NULL;
}

__attribute__((constructor)) static void on_load(void) {
    if (!is_game_process()) {
        return;
    }
    append_log("preload: loaded into %d", (int)getpid());
    describe_self();
}
