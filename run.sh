#!/usr/bin/env bash
# Builds the Windows plugin/injector, launches Phasmophobia through Proton and
# injects the plugin. The plugin writes a log and can draw an overlay.
#
#   ./run.sh              launch the game, inject, tail the log
#   ./run.sh --draw       same, plus the in-game text overlay (PHA_DRAW=1)
#   ./run.sh --no-launch  inject into an already running game
#   ./run.sh --build      only build the plugin and injector
#   ./run.sh --log        only tail the log
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
STEAM="${STEAM_ROOT:-$HOME/.local/share/Steam}"
GAME="$STEAM/steamapps/common/Phasmophobia"
COMPAT="$STEAM/steamapps/compatdata/739630"
BUILD="$ROOT/build-win"
LOG="$COMPAT/pfx/drive_c/users/steamuser/phasmosdk.log"

DRAW=0
MODE=run
for arg in "$@"; do
    case "$arg" in
        --draw) DRAW=1 ;;
        --no-launch) MODE=inject ;;
        --build) MODE=build ;;
        --log) MODE=log ;;
        -h|--help) sed -n '2,9p' "$0"; exit 0 ;;
        *) echo "unknown option: $arg" >&2; exit 2 ;;
    esac
done

find_proton() {
    local candidate
    for candidate in \
        "$STEAM"/compatibilitytools.d/*/proton \
        "$STEAM"/steamapps/common/Proton\ -\ Experimental/proton \
        "$STEAM"/steamapps/common/Proton\ Hotfix/proton; do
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
    if pgrep -f "Phasmophobia.exe" >/dev/null; then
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
    steam -applaunch 739630 >/dev/null 2>&1 || true

    echo -n "waiting for Phasmophobia.exe"
    for _ in $(seq 1 120); do
        if pgrep -f "Phasmophobia.exe" >/dev/null; then
            echo " ok"
            return 0
        fi
        echo -n "."
        sleep 2
    done
    echo " timeout"
    exit 1
}

inject() {
    local proton dll_win
    proton="$(find_proton)" || { echo "Proton not found" >&2; exit 1; }
    dll_win="Z:$(printf '%s' "$BUILD/PhasmoSDKPlugin.dll" | sed 's|/|\\|g')"

    export STEAM_COMPAT_CLIENT_INSTALL_PATH="$STEAM"
    export STEAM_COMPAT_DATA_PATH="$COMPAT"
    export SteamAppId=739630
    export SteamGameId=739630
    export PHA_DRAW="$DRAW"

    echo "injecting $dll_win"
    "$proton" run "$BUILD/phasmo-injector.exe" "$dll_win"
}

tail_log() {
    touch "$LOG" 2>/dev/null || true
    echo "log: $LOG"
    tail -n 40 -f "$LOG"
}

case "$MODE" in
    build) build ;;
    log) tail_log ;;
    inject) inject; tail_log ;;
    run) build; launch; sleep 2; inject; tail_log ;;
esac
