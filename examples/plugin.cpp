// Injected plugin: initialises the SDK inside Phasmophobia and writes a log.
//
// Loaded by examples/injector.cpp after the game starts. Everything runs on a
// worker thread: the SDK resolves classes and reads fields/offsets, which is
// safe from a background thread as long as we do not call engine APIs that
// expect the main thread. The optional overlay is drawn from an OnGUI hook,
// which *is* the main thread.
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>

#include "Sdk.h"
#include "game/Game.h"
#include "il2cpp/String.h"
#include "platform/Hook.h"
#include "unity/GUI.h"
#include "unity/Transform.h"

#if defined(_WIN32)
#include <windows.h>
#endif

namespace {

std::mutex g_log_mutex;

#if defined(_WIN32)
std::string LogPath() {
    char buffer[MAX_PATH] = {};
    if (GetEnvironmentVariableA("USERPROFILE", buffer, MAX_PATH) > 0) {
        return std::string(buffer) + "\\phasmosdk.log";
    }
    return "C:\\phasmosdk.log";
}

void Log(const char* format, ...) {
    std::lock_guard<std::mutex> lock(g_log_mutex);
    std::FILE* file = std::fopen(LogPath().c_str(), "a");
    if (file == nullptr) {
        return;
    }
    const unsigned long long tick = GetTickCount64();
    std::fprintf(file, "[%llu] ", tick);
    va_list args;
    va_start(args, format);
    std::vfprintf(file, format, args);
    va_end(args);
    std::fprintf(file, "\n");
    std::fclose(file);
}
#else
void Log(const char*, ...) {}
#endif

// Text shown by the overlay, updated by the worker thread.
std::mutex g_overlay_mutex;
std::string g_overlay = "PhasmoSDK: starting...";

void SetOverlay(const std::string& text) {
    std::lock_guard<std::mutex> lock(g_overlay_mutex);
    g_overlay = text;
}

std::string GetOverlay() {
    std::lock_guard<std::mutex> lock(g_overlay_mutex);
    return g_overlay;
}

using OnGuiFn = void (*)(void* self);

void OnGuiDetour(void* /*self*/) {
    const std::string text = GetOverlay();
    // Top-left corner, 20px tall rows.
    pha::unity::GUI::Label(pha::unity::Rect{10.0f, 10.0f, 900.0f, 20.0f}, text);
}

// Tries to hook the OnGUI of a live object. Hooking is destructive: the game's
// own overlay is replaced by ours, which is acceptable for a debug tool.
bool InstallOverlayHook() {
    struct Candidate {
        const char* class_name;
        const char* method_name;
        OnGuiFn detour;
    };
    // Classes that declare a parameterless OnGUI in this build.
    static const Candidate kCandidates[] = {
        {"NetworkStats", "OnGUI", &OnGuiDetour},
        {"UI_Debug_DebugOverlay", "OnGUI", &OnGuiDetour},
        {"DebugInputBindings", "OnGUI", &OnGuiDetour},
    };

    for (const Candidate& candidate : kCandidates) {
        pha::il2cpp::Class klass = pha::il2cpp::Class::Find(candidate.class_name);
        if (!klass) {
            continue;
        }
        // The method must exist and the class must have at least one instance,
        // otherwise its OnGUI never runs.
        pha::il2cpp::Method method = klass.GetMethod(candidate.method_name, 0);
        if (!method) {
            continue;
        }
        auto instances = pha::unity::Object::FindObjectsOfType(klass);
        if (!instances || instances.Size() == 0) {
            continue;
        }
        void* target = reinterpret_cast<void*>(
            const_cast<pha::il2cpp::Il2CppMethodPointer*>(&method.info()->methodPointer)[0]);
        if (pha::platform::InstallTrampolineFreeHook(target, reinterpret_cast<void*>(candidate.detour))) {
            Log("overlay hook installed on %s.OnGUI (%p)", candidate.class_name, target);
            return true;
        }
        Log("could not hook %s.OnGUI (%p)", candidate.class_name, target);
    }
    return false;
}

void Worker() {
    Log("plugin loaded, waiting for GameAssembly.dll");
    while (GetModuleHandleA("GameAssembly.dll") == nullptr) {
        Sleep(200);
    }
    Log("GameAssembly.dll found, initialising SDK");
    if (!pha::Sdk::Initialize()) {
        Log("Sdk::Initialize failed");
        return;
    }
    const pha::Sdk::Version version = pha::Sdk::GetVersion();
    Log("Phasmophobia %s | Unity %s | build %s", version.game.c_str(), version.unity.c_str(),
        version.build_guid.c_str());
    if (!pha::Sdk::Validate()) {
        Log("Sdk::Validate failed: build does not match the generated SDK");
        return;
    }
    Log("SDK validated");

    auto overlay_enabled = [] {
        char draw[8] = {};
        if (GetEnvironmentVariableA("PHA_DRAW", draw, sizeof(draw)) > 0 && draw[0] == '1') {
            return true;
        }
        // A marker file toggles the overlay without relaunching the game.
        char profile[MAX_PATH] = {};
        std::string marker = "C:\\phasmosdk.draw";
        if (GetEnvironmentVariableA("USERPROFILE", profile, MAX_PATH) > 0) {
            marker = std::string(profile) + "\\phasmosdk.draw";
        }
        return GetFileAttributesA(marker.c_str()) != INVALID_FILE_ATTRIBUTES;
    };

    if (!overlay_enabled()) {
        Log("overlay disabled (set PHA_DRAW=1 or create %%USERPROFILE%%\\phasmosdk.draw)");
    }

    for (unsigned frame = 0;; ++frame) {
        if ((frame % 5) == 0 && overlay_enabled()) {
            if (InstallOverlayHook()) {
                break;
            }
        }
        Sleep(1000);
    }

    for (;;) {
        auto* player = pha::unity::FindObjectOfType<pha::game::Player>();
        if (player == nullptr) {
            SetOverlay("PhasmoSDK: waiting for player");
            Sleep(1000);
            continue;
        }
        const pha::unity::Transform* transform = player->GetTransform();
        const pha::unity::Vector3 position = transform != nullptr ? transform->position()
                                                                  : pha::unity::Vector3{};
        std::string room = "?";
        if (player->currentRoom != nullptr) {
            room = player->currentRoom->roomName != nullptr
                       ? pha::il2cpp::String(player->currentRoom->roomName).ToUtf8()
                       : "?";
        }
        char line[256] = {};
        std::snprintf(line, sizeof(line), "PhasmoSDK | fps-pos %.2f %.2f %.2f | room %s | dead %d",
                      position.x, position.y, position.z, room.c_str(),
                      static_cast<int>(player->isDead));
        SetOverlay(line);
        Log("%s", line);
        Sleep(1000);
    }
}

}  // namespace

#if defined(_WIN32)
BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        HANDLE thread = CreateThread(nullptr, 0, [](LPVOID) -> DWORD {
            Worker();
            return 0;
        }, nullptr, 0, nullptr);
        if (thread != nullptr) {
            CloseHandle(thread);
        }
    }
    return TRUE;
}
#endif
