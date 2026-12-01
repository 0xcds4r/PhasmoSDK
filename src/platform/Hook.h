// Minimal x64 detour used by the injected plugin.
//
// The hook is deliberately destructive: the first bytes of the target are
// replaced with an absolute jump and the original body is not called. That is
// fine for a debug OnGUI (we draw our overlay instead of the game's debug one)
// and it removes the need for an instruction-length decoder, which is the main
// source of crashes in hand-written hooks.
#pragma once

namespace pha::platform {

// Installs `detour` at `target`. Returns the previous protection state on
// success, nullptr otherwise. Only supported on Windows.
bool InstallTrampolineFreeHook(void* target, void* detour);

}  // namespace pha::platform
