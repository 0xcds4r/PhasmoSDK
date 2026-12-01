// Direct3D 11 Present hook + ImGui overlay.
//
// Drawing through Unity's OnGUI requires a managed callback on a live
// component and a code-patching hook, which is fragile. Hooking Present keeps
// the game untouched: only the vtable slot of IDXGISwapChain::Present is
// redirected, the original function is still called, and the overlay is drawn
// straight into the back buffer before the frame is presented.
#pragma once

#include <functional>

namespace pha::platform {

using LogSink = void (*)(const char* message);

// Installs the hook and initialises ImGui. `draw` is invoked once per frame on
// the render thread and must not block; the thread is attached to il2cpp
// before the first call, so game queries from it are valid.
//
// Returns false when D3D11 is unavailable or the vtable cannot be patched.
bool InstallD3D11Overlay(const std::function<void()>& draw, LogSink log);

// Runs `tick` on the thread that owns the game window (the script/main
// thread) every `interval_ms` milliseconds, by subclassing its window proc and
// asking for WM_TIMER. Unity's object lookup and most managed APIs refuse to
// run anywhere else, and a throw from a foreign thread has no handler and
// kills the process. Must be called after InstallD3D11Overlay reported a
// window.
bool InstallMainThreadTick(unsigned interval_ms, const std::function<void()>& tick);

}  // namespace pha::platform
