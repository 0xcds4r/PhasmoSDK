#!/usr/bin/env bash
# Builds the Windows plugin/injector, launches Phasmophobia through Proton and
# injects the plugin. The plugin writes a log and can draw an overlay.
#
#   ./run.sh              launch the game, inject, tail the log
#   ./run.sh --draw       same, plus the in-game text overlay (PHA_DRAW=1)
#   ./run.sh --no-launch  inject into an already running game
#   ./run.sh --build      only build the plugin and injector
#   ./run.sh --log        only tail the log
#   ./run.sh --preload    run the game with the Linux preload library
#                        (no Windows module inside the process at all)
#   ./run.sh --vk         same, plus the Vulkan layer that sees every frame
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
STEAM="${STEAM_ROOT:-$HOME/.local/share/Steam}"
GAME="$STEAM/steamapps/common/Phasmophobia"
COMPAT="$STEAM/steamapps/compatdata/739630"
BUILD="$ROOT/build-win"
LOG="$COMPAT/pfx/drive_c/users/steamuser/phasmosdk.log"
PLAYER_LOG="$COMPAT/pfx/drive_c/users/steamuser/AppData/LocalLow/Kinetic Games/Phasmophobia/Player.log"

DRAW=0
NOOP=0
MAP=0
MODE=run
for arg in "$@"; do
    case "$arg" in
        --draw) DRAW=1 ;;
        --noop) NOOP=1 ;;
        --noopmin) NOOP=2 ;;
        --map) MAP=1 ;;
        --no-launch) MODE=inject ;;
        --build) MODE=build ;;
        --log) MODE=log ;;
        --preload) MODE=preload ;;
        --vk) MODE=vk ;;
        -h|--help) sed -n '2,9p' "$0"; exit 0 ;;
        *) echo "unknown option: $arg" >&2; exit 2 ;;
    esac
done

# Wine names the process after the exe (truncated to 15 chars), which is far
# more reliable than matching the full command line: "Phasmophobia.exe" also
# appears in unrelated command lines (Steam wrappers, this script's own args).
game_pid() {
    local proc comm
    for proc in /proc/[0-9]*; do
        read -r comm < "$proc/comm" 2>/dev/null || continue
        case "$comm" in
            Phasmophobia*) echo "${proc#/proc/}"; return 0 ;;
        esac
    done
    return 1
}

# The injector must run under exactly the same Proton as the game: different
# builds ship different wineserver binaries and mixing them fails with
# "wine client error: version mismatch".
# Proton to *start* a game with: the one Steam would use for this app.
default_proton() {
    local candidate
    for candidate in \
        "$STEAM"/steamapps/common/Proton\ -\ Experimental/proton \
        "$STEAM"/steamapps/common/Proton\ Hotfix/proton \
        "$STEAM"/compatibilitytools.d/*/proton; do
        if [[ -x "$candidate" ]]; then
            echo "$candidate"
            return 0
        fi
    done
    return 1
}

proton_for_game() {
    local pid
    pid="$(game_pid)"
    while [[ -n "${pid:-}" && "$pid" -gt 1 ]]; do
        local cmd first
        cmd="$(tr '\0' ' ' < "/proc/$pid/cmdline" 2>/dev/null || true)"
        for token in $cmd; do
            case "$token" in
                */proton)
                    if [[ -x "$token" ]]; then
                        echo "$token"
                        return 0
                    fi
                    ;;
            esac
        done
        pid="$(awk '{print $4}' "/proc/$pid/stat" 2>/dev/null)"
    done

    # Fallback: Steam's default tool for this app.
    local candidate
    for candidate in \
        "$STEAM"/steamapps/common/Proton\ -\ Experimental/proton \
        "$STEAM"/steamapps/common/Proton\ Hotfix/proton \
        "$STEAM"/compatibilitytools.d/*/proton; do
        if [[ -x "$candidate" ]]; then
            echo "$candidate"
            return 0
        fi
    done
    return 1
}

build() {
    if ! command -v x86_64-w64-mingw32-g++ >/dev/null; then
        echo "x86_64-w64-mingw32-g++ not found (install mingw-w64)" >&2
        exit 1
    fi
    cmake -S "$ROOT" -B "$BUILD" \
        -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/mingw-w64.cmake" \
        -DPHA_BUILD_PLUGIN=ON -DCMAKE_BUILD_TYPE=Release >/dev/null
    cmake --build "$BUILD" -j"$(nproc)" >/dev/null
    echo "built: $BUILD/PhasmoSDKPlugin.dll, $BUILD/phasmo-injector.exe"
}

launch() {
    [[ -x "$GAME/Phasmophobia.exe" ]] || { echo "game not found: $GAME" >&2; exit 1; }
    if game_pid >/dev/null; then
        echo "game already running, injecting into it"
        return 0
    fi

    # The plugin reads this marker every few seconds, so the overlay can be
    # toggled even while the game is already running.
    if [[ "$DRAW" == "1" ]]; then
        mkdir -p "$COMPAT/pfx/drive_c/users/steamuser" 2>/dev/null || true
        touch "$COMPAT/pfx/drive_c/users/steamuser/phasmosdk.draw" 2>/dev/null || true
    fi

    echo "launching Phasmophobia through Steam"
    export PHA_DRAW="$DRAW"
    LAUNCH_TS=$(date +%s)
    steam -applaunch 739630 >/dev/null 2>&1 || true

    echo -n "waiting for Phasmophobia.exe"
    for _ in $(seq 1 120); do
        if game_pid >/dev/null; then
            echo " ok"
            return 0
        fi
        echo -n "."
        sleep 2
    done
    echo " timeout"
    exit 1
}

# Injects only after the game finished booting: il2cpp and the managed
# assemblies exist much earlier, but a plugin that hooks Present or the window
# procedure during the loading screen leaves the game stuck at "Initializing".
# "Loaded Level: Main Menu" is written by the game itself once the menu scene
# is running, which is the first moment injection is harmless.
wait_for_ready() {
    LAUNCH_TS=${LAUNCH_TS:-0}
    local deadline=$((SECONDS + 240))
    echo -n "waiting for the game to finish initialising"
    while (( SECONDS < deadline )); do
        if ! game_pid >/dev/null; then
            echo " game exited"
            exit 1
        fi
        # The mtime check rejects the previous session's log: Unity rewrites
        # Player.log on startup, so an old file must not count.
        if [[ -f "$PLAYER_LOG" ]] && (( $(stat -c %Y "$PLAYER_LOG") >= LAUNCH_TS )) &&
            grep -q "Loaded Level: Main Menu" "$PLAYER_LOG"; then
            echo " ok"
            sleep 3  # let the menu finish settling
            return 0
        fi
        echo -n "."
        sleep 2
    done
    echo " timeout"
    return 1
}

inject() {
    local proton dll_win
    proton="$(proton_for_game)" || { echo "Proton not found" >&2; exit 1; }
    echo "using Proton: $proton"
    dll_win="Z:$(printf '%s' "$BUILD/PhasmoSDKPlugin.dll" | sed 's|/|\\|g')"

    export STEAM_COMPAT_CLIENT_INSTALL_PATH="$STEAM"
    export STEAM_COMPAT_DATA_PATH="$COMPAT"
    export SteamAppId=739630
    export SteamGameId=739630
    export PHA_DRAW="$DRAW"

    if [[ "${NOOP:-0}" == "1" ]]; then
        dll_win="Z:$(printf '%s' "$BUILD/PhasmoNoop.dll" | sed 's|/|\\|g')"
    elif [[ "${NOOP:-0}" == "2" ]]; then
        x86_64-w64-mingw32-gcc -shared -nostdlib -Wl,--entry,DllMain \
            -o "$BUILD/PhasmoNoopMin.dll" "$ROOT/examples/noop_min.c" -lkernel32 || exit 1
        dll_win="Z:$(printf '%s' "$BUILD/PhasmoNoopMin.dll" | sed 's|/|\\|g')"
    fi
    if [[ "${MAP:-0}" == "1" ]]; then
        export PHASMO_MANUAL_MAP=1
        echo "injecting (manual map) $dll_win"
    else
        echo "injecting $dll_win"
    fi
    "$proton" run "$BUILD/phasmo-injector.exe" "$dll_win"
}

# The quietest way in: a Linux library mapped by ld.so before the process
# starts. The Windows loader never sees it - no PE module, no PEB entry, no
# LoadLibrary call, no remote thread - and the game files are untouched.
preload() {
    local proton
    proton="$(default_proton)" || { echo "Proton not found" >&2; exit 1; }
    cc -shared -fPIC -O2 -o "$ROOT/build-native/libphasmosdk_preload.so" \
        "$ROOT/native/preload.c" -ldl || exit 1
    echo "preload library: $ROOT/build-native/libphasmosdk_preload.so"
    export LD_PRELOAD="$ROOT/build-native/libphasmosdk_preload.so"
    export STEAM_COMPAT_CLIENT_INSTALL_PATH="$STEAM"
    export STEAM_COMPAT_DATA_PATH="$COMPAT"
    export SteamAppId=739630
    export SteamGameId=739630
    echo "launching Phasmophobia with the preload"
    "$proton" run "$GAME/Phasmophobia.exe" >/dev/null 2>&1 &
    sleep 5
    echo "preload log: /tmp/phasmosdk-preload.log"
    tail -n 20 -f /tmp/phasmosdk-preload.log
}

# Vulkan layer: libvulkan loads it inside the game (DXVK included), so every
# vkQueuePresentKHR goes through us without touching a single game file.
vk_layer() {
    local proton
    proton="$(default_proton)" || { echo "Proton not found" >&2; exit 1; }
    cc -shared -fPIC -O2 -o "$ROOT/build-native/libphasmovk_overlay.so" \
        "$ROOT/native/vkoverlay.c" "$ROOT/native/gamestate.c" \
        "$ROOT/native/il2cpp_bridge.c" "$ROOT/native/evdevinput.c" "$ROOT/native/perf.c" "$ROOT/native/crash.c" "$ROOT/native/font.c" "$ROOT/native/winabi.S" \
        "$ROOT/native/camera_hook.S" "$ROOT/native/hde64.c" \
        -ldl -lpthread -lm || exit 1
    cp "$ROOT/native/VK_LAYER_PHASMO_overlay.x86_64.json" "$ROOT/build-native/"
    export LD_PRELOAD="$ROOT/build-native/libphasmosdk_preload.so"
    export VK_LAYER_PATH="${PHASMO_VK_EXTRA_LAYER_PATH:+$PHASMO_VK_EXTRA_LAYER_PATH:}$ROOT/build-native"
    export VK_INSTANCE_LAYERS="${PHASMO_VK_EXTRA_LAYERS:+$PHASMO_VK_EXTRA_LAYERS:}VK_LAYER_PHASMO_overlay"
    export PHASMO_VK_OVERLAY=1
    export STEAM_COMPAT_CLIENT_INSTALL_PATH="$STEAM"
    export STEAM_COMPAT_DATA_PATH="$COMPAT"
    export SteamAppId=739630
    export SteamGameId=739630
    echo "frame log: /tmp/phasmosdk-vk.log"
    "$proton" run "$GAME/Phasmophobia.exe" >/dev/null 2>&1 &
    sleep 5
    tail -n 20 -f /tmp/phasmosdk-vk.log
}

tail_log() {
    touch "$LOG" 2>/dev/null || true
    echo "log: $LOG"
    tail -n 40 -f "$LOG"
}

case "$MODE" in
    build) build ;;
    log) tail_log ;;
    preload) preload ;;
    vk) vk_layer ;;
    inject) inject; tail_log ;;
    run)
        build
        launch
        if ! wait_for_ready; then
            echo "game did not reach the main menu; inject later with: "\
                 "$0 --no-launch" >&2
            exit 1
        fi
        inject
        tail_log
        ;;
esac
