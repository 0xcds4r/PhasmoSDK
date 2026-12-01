// Injected plugin: initialises the SDK inside Phasmophobia, writes a log and
// draws an ImGui overlay on top of the game.
//
// Drawing happens in a hook of IDXGISwapChain::Present, not in Unity's OnGUI:
// Present is called once per frame on a thread that can be attached to il2cpp,
// so the overlay does not depend on a live MonoBehaviour and never patches
// managed code. The game's own rendering is untouched: we draw into the back
// buffer right before the original Present.
#include <atomic>
#include <cstring>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>

#include <imgui.h>

#include "Sdk.h"
#include "diagnostics/FieldWatch.h"
#include "game/types/Game/GhostAI.h"
#include "game/types/Game/GhostModel.h"
#include "game/types/Game/LevelController.h"
#include "unity/Camera.h"
#include "game/Game.h"
#include "il2cpp/Api.h"
#include "il2cpp/String.h"
#include "platform/D3D11Overlay.h"
#include "unity/Application.h"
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

void LogSink(const char* message) { Log("%s", message); }

#else

void Log(const char*, ...) {}
void LogSink(const char*) {}

#endif

// Marker files let the overlay be reconfigured without relaunching the game.
bool FileMarker(const char* name) {
#if defined(_WIN32)
    char profile[MAX_PATH] = {};
    std::string path = std::string("C:\\") + name;
    if (GetEnvironmentVariableA("USERPROFILE", profile, MAX_PATH) > 0) {
        path = std::string(profile) + "\\" + name;
    }
    return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES;
#else
    (void)name;
    return false;
#endif
}

bool OverlayEnabled() {
#if defined(_WIN32)
    char draw[8] = {};
    if (GetEnvironmentVariableA("PHA_DRAW", draw, sizeof(draw)) > 0 && draw[0] == '1') {
        return true;
    }
#endif
    return FileMarker("phasmosdk.draw");
}

// State shown by the overlay. Written on the render thread, read on the same
// thread, but guarded anyway in case the worker thread ever touches it.
struct Hud {
    std::string position;
    std::string room;
    std::string player;
};

// --- ghost skeleton ---------------------------------------------------------

struct BoneSegment {
    float x1, y1, x2, y2;
};

static const int kBonePairs[][2] = {
    {10, 9},  {9, 8},   {8, 7},   {7, 0},   {11, 13}, {13, 15}, {15, 17}, {12, 14},
    {14, 16}, {16, 18}, {0, 1},   {1, 3},   {3, 5},   {0, 2},   {2, 4},   {4, 6},
};

std::mutex g_esp_mutex;
BoneSegment g_esp[24];
int g_esp_count = 0;

std::mutex g_hud_mutex;
Hud g_hud;
bool g_visible = true;
float g_fps = 0.0f;

// Runs on the game's main thread (window timer). Only plain memory reads: the
// game's own singleton is reached through Network's static instance field, so
// no managed call is needed and nothing can throw.
void UpdateHud() {
    static bool logged = false;
    auto network_class = pha::game::Network::StaticClass();
    static pha::il2cpp::FieldInfo* instance_field =
        network_class.FindStaticFieldOfType(network_class);

    Hud next;
    if (instance_field == nullptr) {
        next.player = "Network.instance not found";
        std::lock_guard<std::mutex> lock(g_hud_mutex);
        g_hud = next;
        return;
    }

    pha::game::Network* network = nullptr;
    pha::il2cpp::api::Get().field_static_get_value(instance_field, &network);
    auto* player = network != nullptr ? network->field_28 : nullptr;

    if (player == nullptr) {
        next.player = network != nullptr ? "waiting for the local player" : "waiting for Network";
        std::lock_guard<std::mutex> lock(g_hud_mutex);
        g_hud = next;
        return;
    }
    if (!logged) {
        logged = true;
        Log("overlay: local player %p", static_cast<void*>(player));
    }

    // Game state from plain memory reads, no managed calls: the level singleton
    // only exists inside a contract, and the room is nulled while a scene
    // loads. Anything else is the menu/lobby.
    static pha::il2cpp::FieldInfo* level_field = nullptr;
    if (level_field == nullptr) {
        auto level_class = pha::game::LevelController::StaticClass();
        level_field = level_class.FindStaticFieldOfType(level_class);
    }
    pha::game::LevelController* level = nullptr;
    if (level_field != nullptr) {
        pha::il2cpp::api::Get().field_static_get_value(level_field, &level);
    }

    // While a scene loads the player has no room and the game main thread is
    // inside its loading loop: calling managed methods from the window timer at
    // that point deadlocks it ("Initializing..." forever). Only plain field
    // reads happen until the level is in.
    // currentRoom may still hold the previous level's object while the next one
    // loads, so the pointer is not enough: the native side must be alive too.
    const bool room_alive = player->currentRoom != nullptr &&
                            player->currentRoom->m_CachedPtr != nullptr;
    if (!room_alive) {
        next.player = level != nullptr ? "loading level..." : "in menu/lobby";
        std::lock_guard<std::mutex> lock(g_hud_mutex);
        g_hud = next;
        return;
    }

    // The transform getters are managed calls, so they go through the
    // exception-safe path: a refused call must not take the process down.
    const pha::unity::Transform* transform = player->TryGetTransform();
    pha::unity::Vector3 position;
    if (transform != nullptr && transform->TryGetPosition(&position)) {
        char line[128] = {};
        std::snprintf(line, sizeof(line), "position  %.2f  %.2f  %.2f", position.x, position.y,
                      position.z);
        next.position = line;
    } else {
        next.position = "position  -";
    }

    if (player->currentRoom != nullptr && player->currentRoom->roomName != nullptr) {
        next.room = "room      " + pha::il2cpp::String(player->currentRoom->roomName).ToUtf8();
    } else {
        next.room = "room      <none>";
    }

    char state[96] = {};
    std::snprintf(state, sizeof(state), "player    %s%s", player->isDead ? "dead" : "alive",
                  player->isDyingLocally ? ", dying" : "");
    next.player = state;

    {
        std::lock_guard<std::mutex> lock(g_hud_mutex);
        g_hud = next;
    }

    // --- ghost skeleton -----------------------------------------------------
    {
        static pha::il2cpp::Method bone_method;
        static pha::il2cpp::Class animator_class;
        static bool lookups_done = false;
        if (!lookups_done) {
            lookups_done = true;
            animator_class = pha::il2cpp::Class::Find("UnityEngine.Animator");
            bone_method = animator_class.GetMethod("GetBoneTransform", 1);
            Log("esp: Animator %p, GetBoneTransform %p", animator_class.raw(),
                static_cast<const void*>(bone_method.info()));
        }

        static unsigned tick = 0;
        static pha::unity::Camera* cached_camera = nullptr;
        static unsigned camera_tick = 0;
        BoneSegment segments[24];
        int count = 0;
        if ((tick++ % 3) != 0) {
            std::lock_guard<std::mutex> lock(g_esp_mutex);
            std::memcpy(segments, g_esp, sizeof(segments));
            count = g_esp_count;
        } else {
        // FindObjectOfType + GetComponent crash this build right after
        // injection even through il2cpp_runtime_invoke, so the typed fields are
        // used again: they only read memory and have never taken the game down.
        auto* ghost = level != nullptr ? level->currentGhost : nullptr;
        static pha::il2cpp::Il2CppClass* ghost_class = pha::game::GhostAI::StaticClass().raw();
        if (ghost != nullptr &&
            (ghost->klass != ghost_class || ghost->m_CachedPtr == nullptr)) {
            ghost = nullptr;
        }
        if (cached_camera == nullptr || (camera_tick++ % 20) == 0) {
            cached_camera = ghost != nullptr ? pha::unity::Camera::main() : nullptr;
        }
        auto* camera = cached_camera;
        auto* model = ghost != nullptr ? ghost->field_60 : nullptr;
        if (model != nullptr && model->m_CachedPtr == nullptr) {
            model = nullptr;
        }
        auto* animator = model != nullptr ? model->anim : nullptr;
        if (animator != nullptr &&
            reinterpret_cast<const pha::unity::Object*>(animator)->m_CachedPtr == nullptr) {
            animator = nullptr;
        }

        if (camera != nullptr && animator != nullptr && bone_method) {
            const int pair_count = static_cast<int>(sizeof(kBonePairs) / sizeof(kBonePairs[0]));
            for (int i = 0; i < pair_count && count < 24; ++i) {
                pha::unity::Vector3 points[2];
                bool ok = true;
                for (int endpoint = 0; endpoint < 2; ++endpoint) {
                    auto* bone = reinterpret_cast<pha::unity::Transform*>(
                        bone_method.Invoke<pha::il2cpp::Il2CppObject*>(animator, kBonePairs[i][endpoint]));
                    if (bone == nullptr || !bone->TryGetPosition(&points[endpoint])) {
                        ok = false;
                        break;
                    }
                }
                if (!ok) {
                    continue;
                }
                pha::unity::Vector3 screen[2];
                for (int endpoint = 0; endpoint < 2; ++endpoint) {
                    screen[endpoint] = camera->WorldToScreenPoint(points[endpoint]);
                    if (screen[endpoint].z <= 0.0f) {
                        ok = false;
                        break;
                    }
                }
                if (!ok) {
                    continue;
                }
                segments[count++] = {screen[0].x, screen[0].y, screen[1].x, screen[1].y};
            }
        }
        std::lock_guard<std::mutex> lock(g_esp_mutex);
        std::memcpy(g_esp, segments, sizeof(segments));
        g_esp_count = count;
        }
    }

    // `phasmosdk.watch` turns the overlay into a naming aid: every change of a
    // primitive Player field is logged with its offset, so an unknown
    // `field_2a` gets identified by what it does.
    if (FileMarker("phasmosdk.watch")) {
        pha::diagnostics::WatchFields(
            "Player", player->klass, player,
            [](const std::string& line) { Log("%s", line.c_str()); });
    } else {
        pha::diagnostics::ResetWatch();
    }
}

void DrawHud() {
    static bool first_frame = true;
    if (first_frame) {
        first_frame = false;
        Log("overlay: first frame drawn");
    }
    static bool toggle_down = false;
    const bool down = (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
    if (down && !toggle_down) {
        g_visible = !g_visible;
        Log("overlay %s (F8)", g_visible ? "shown" : "hidden");
    }
    toggle_down = down;

    // Present is per frame, which is exactly what an FPS counter needs.
    static unsigned long long window_start = GetTickCount64();
    static unsigned frames = 0;
    frames++;
    const unsigned long long now = GetTickCount64();
    if (now - window_start >= 1000) {
        g_fps = frames * 1000.0f / static_cast<float>(now - window_start);
        frames = 0;
        window_start = now;
    }

    // The overlay window only exists after the first rendered frame, so the
    // main-thread tick is installed here rather than by the worker.
    static bool tick_installed = false;
    if (!tick_installed && !FileMarker("phasmosdk.notick")) {
        tick_installed = pha::platform::InstallMainThreadTick(50, &UpdateHud);
        if (tick_installed) {
            Log("overlay: managed domain %p", pha::il2cpp::api::Domain());
        }
    }


    // Ghost skeleton, drawn straight into the frame through ImGui.
    {
        BoneSegment segments[24];
        int count = 0;
        {
            std::lock_guard<std::mutex> lock(g_esp_mutex);
            std::memcpy(segments, g_esp, sizeof(segments));
            count = g_esp_count;
        }
        const float height = ImGui::GetIO().DisplaySize.y;
        ImDrawList* draw = ImGui::GetForegroundDrawList();
        for (int i = 0; i < count; ++i) {
            draw->AddLine(ImVec2(segments[i].x1, height - segments[i].y1),
                          ImVec2(segments[i].x2, height - segments[i].y2),
                          IM_COL32(80, 255, 120, 255), 2.0f);
        }
    }

    if (!g_visible) {
        return;
    }

    Hud hud;
    {
        std::lock_guard<std::mutex> lock(g_hud_mutex);
        hud = g_hud;
    }

    char header[128] = {};
    std::snprintf(header, sizeof(header), "PhasmoSDK  |  %.0f fps", g_fps);

    const char* lines[] = {
        header,
        hud.position.empty() ? "position  -" : hud.position.c_str(),
        hud.room.empty() ? "room      -" : hud.room.c_str(),
        hud.player.empty() ? "player    -" : hud.player.c_str(),
    };
    constexpr int kLineCount = static_cast<int>(sizeof(lines) / sizeof(lines[0]));
    constexpr float kLineHeight = 24.0f;
    constexpr float kPadding = 10.0f;

    const ImVec2 origin(16.0f, 14.0f);
    float width = 0.0f;
    for (const char* line : lines) {
        const float line_width = ImGui::CalcTextSize(line).x;
        if (line_width > width) {
            width = line_width;
        }
    }

    ImDrawList* draw = ImGui::GetForegroundDrawList();
    draw->AddRectFilled(ImVec2(origin.x - kPadding, origin.y - kPadding),
                        ImVec2(origin.x + width + kPadding,
                               origin.y + kLineCount * kLineHeight + kPadding - 6.0f),
                        IM_COL32(8, 10, 12, 160), 8.0f);
    for (int i = 0; i < kLineCount; ++i) {
        draw->AddText(ImVec2(origin.x, origin.y + i * kLineHeight),
                      i == 0 ? IM_COL32(120, 255, 140, 255) : IM_COL32(235, 235, 235, 255),
                      lines[i]);
    }
}


void Worker() {
    Log("plugin loaded, waiting for GameAssembly.dll");
    while (GetModuleHandleA("GameAssembly.dll") == nullptr) {
        Sleep(200);
    }

    Log("GameAssembly.dll found, waiting for the il2cpp runtime");
    // GameAssembly.dll is mapped long before il2cpp_init finishes; calling into
    // the runtime too early takes the game down. Give it time, then retry.
    bool initialised = false;
    for (int attempt = 0; attempt < 60; ++attempt) {
        Sleep(1000);
        if (pha::Sdk::Initialize()) {
            initialised = true;
            break;
        }
    }
    if (!initialised) {
        Log("Sdk::Initialize failed");
        return;
    }

    // Our worker is a thread the game does not know about. Every managed call
    // it makes (Validate, the version getters) needs a runtime thread state,
    // otherwise the GC sees foreign frames and the damage shows up later, e.g.
    // a scene that never finishes loading or audio that stops.
    pha::il2cpp::api::ThreadAttach();

    const pha::Sdk::Version version = pha::Sdk::GetVersion();
    Log("Phasmophobia %s | Unity %s | build %s", version.game.c_str(), version.unity.c_str(),
        version.build_guid.c_str());

    // The injection can land before the game's assemblies are loaded, so the
    // class lookups fail for a moment. Retry instead of giving up.
    bool validated = false;
    for (int attempt = 0; attempt < 120; ++attempt) {
        if (pha::Sdk::Validate()) {
            validated = true;
            break;
        }
        Sleep(500);
    }
    if (!validated) {
        Log("Sdk::Validate failed: build does not match the generated SDK");
        return;
    }
    Log("SDK validated (il2cpp thread API: %s)",
        pha::il2cpp::api::HasThreadApi() ? "yes" : "no");

#if defined(_WIN32)
    if (!OverlayEnabled()) {
        Log("overlay disabled (set PHA_DRAW=1 or create %USERPROFILE%\\phasmosdk.draw)");
        // The thread stays attached: exiting while attached leaves the runtime
        // with a stale thread state, which later stalls a scene load.
        for (;;) {
            Sleep(1000);
        }
    }
    if (!pha::platform::InstallD3D11Overlay(&DrawHud, &LogSink)) {
        Log("overlay unavailable: no Direct3D 11 swap chain to hook");
        return;
    }
    Log("overlay installed; F8 hides/shows it");
#else
    Log("overlay is Windows-only");
#endif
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
