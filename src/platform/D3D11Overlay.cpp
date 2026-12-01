#include "platform/D3D11Overlay.h"

#if defined(_WIN32)

#include <windows.h>

#include <d3d11.h>
#include <dxgi.h>

#include <atomic>
#include <cstdio>

#include <imgui.h>
#include <backends/imgui_impl_dx11.h>
#include <backends/imgui_impl_win32.h>

#include "il2cpp/Api.h"

namespace pha::platform {
namespace {

// Index of IDXGISwapChain::Present in the COM vtable:
// IUnknown (3) + IDXGIObject (4) + IDXGIDeviceSubObject (1) = 8.
constexpr size_t kPresentIndex = 8;

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain* swap_chain, UINT sync_interval,
                                              UINT flags);

PresentFn g_original_present = nullptr;
std::function<void()> g_draw;
LogSink g_log = nullptr;
std::atomic<bool> g_broken{false};
bool g_initialised = false;

ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_context = nullptr;
ID3D11RenderTargetView* g_render_target = nullptr;
ID3D11Texture2D* g_back_buffer = nullptr;
HWND g_window = nullptr;
UINT g_width = 0;
UINT g_height = 0;

// Main-thread tick: the game window's message loop is the only reliable
// "script thread" we can get to without patching game code.
constexpr UINT_PTR kTickTimerId = 0x50484;
WNDPROC g_previous_window_proc = nullptr;
std::function<void()> g_tick;

LRESULT CALLBACK TickWindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_TIMER && wparam == kTickTimerId && g_tick) {
        g_tick();
    }
    return CallWindowProcW(g_previous_window_proc, window, message, wparam, lparam);
}

void Log(const char* message) {
    if (g_log != nullptr) {
        g_log(message);
    }
}

bool CreateRenderTarget(IDXGISwapChain* swap_chain) {
    ID3D11Texture2D* back_buffer = nullptr;
    if (FAILED(swap_chain->GetBuffer(0, __uuidof(ID3D11Texture2D),
                                     reinterpret_cast<void**>(&back_buffer))) ||
        back_buffer == nullptr) {
        return false;
    }

    D3D11_TEXTURE2D_DESC desc = {};
    back_buffer->GetDesc(&desc);

    // The back buffer changes identity after ResizeBuffers even when the size
    // stays the same, and a render target view keeps pointing at the old
    // texture, so compare the object rather than the dimensions.
    if (g_render_target != nullptr && g_back_buffer == back_buffer) {
        back_buffer->Release();
        return true;
    }

    if (g_render_target != nullptr) {
        g_render_target->Release();
        g_render_target = nullptr;
    }
    if (g_back_buffer != nullptr) {
        g_back_buffer->Release();
        g_back_buffer = nullptr;
    }

    const HRESULT hr = g_device->CreateRenderTargetView(back_buffer, nullptr, &g_render_target);
    if (FAILED(hr) || g_render_target == nullptr) {
        back_buffer->Release();
        return false;
    }
    g_back_buffer = back_buffer;  // keeps the reference
    g_width = desc.Width;
    g_height = desc.Height;
    return true;
}

void ShutdownImGui() {
    if (!g_initialised) {
        return;
    }
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    if (g_render_target != nullptr) {
        g_render_target->Release();
        g_render_target = nullptr;
    }
    if (g_back_buffer != nullptr) {
        g_back_buffer->Release();
        g_back_buffer = nullptr;
    }
    if (g_context != nullptr) {
        g_context->Release();
        g_context = nullptr;
    }
    if (g_device != nullptr) {
        g_device->Release();
        g_device = nullptr;
    }
    g_initialised = false;
    g_width = g_height = 0;
}

bool Initialise(IDXGISwapChain* swap_chain) {
    if (FAILED(swap_chain->GetDevice(__uuidof(ID3D11Device),
                                     reinterpret_cast<void**>(&g_device))) ||
        g_device == nullptr) {
        Log("d3d11: swap chain has no device");
        return false;
    }
    g_device->GetImmediateContext(&g_context);

    DXGI_SWAP_CHAIN_DESC desc = {};
    if (FAILED(swap_chain->GetDesc(&desc))) {
        Log("d3d11: GetDesc failed");
        return false;
    }
    g_window = desc.OutputWindow;

    if (!CreateRenderTarget(swap_chain)) {
        Log("d3d11: could not create the render target");
        return false;
    }

    IMGUI_CHECKVERSION();
    if (ImGui::CreateContext() == nullptr) {
        Log("d3d11: ImGui::CreateContext failed");
        return false;
    }

    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    // The default font is 13px, unreadable at 1080p and above.
    ImFontConfig font_config;
    font_config.SizePixels = 22.0f;
    io.Fonts->AddFontDefault(&font_config);

    if (!ImGui_ImplWin32_Init(g_window)) {
        Log("d3d11: ImGui_ImplWin32_Init failed");
        return false;
    }
    if (!ImGui_ImplDX11_Init(g_device, g_context)) {
        Log("d3d11: ImGui_ImplDX11_Init failed");
        return false;
    }

    g_initialised = true;
    char message[128] = {};
    std::snprintf(message, sizeof(message), "d3d11: overlay ready (%ux%u, hwnd %p)", g_width,
                  g_height, static_cast<void*>(g_window));
    Log(message);
    return true;
}

void RenderFrame(IDXGISwapChain* swap_chain) {
    if (!g_initialised || !CreateRenderTarget(swap_chain)) {
        return;
    }

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    if (g_draw) {
        g_draw();
    }
    ImGui::Render();

    g_context->OMSetRenderTargets(1, &g_render_target, nullptr);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
}

HRESULT STDMETHODCALLTYPE PresentHook(IDXGISwapChain* swap_chain, UINT sync_interval, UINT flags) {
    if (!g_broken.load(std::memory_order_relaxed)) {
        // Attach this (render) thread once: everything below may call managed
        // code from the draw callback.
        il2cpp::api::ThreadAttach();

        if (!g_initialised && !Initialise(swap_chain)) {
            g_broken = true;
            Log("d3d11: overlay disabled after a failed initialisation");
        } else {
            // ImGui is third-party code on a foreign thread: a stray exception
            // would take the whole game down, so it is contained here.
            try {
                RenderFrame(swap_chain);
            } catch (...) {
                g_broken = true;
                Log("d3d11: overlay disabled after an exception");
            }
        }
    }
    const HRESULT result = g_original_present(swap_chain, sync_interval, flags);
    if (result == DXGI_ERROR_DEVICE_REMOVED || result == DXGI_ERROR_DEVICE_RESET) {
        // The game recreates its device; drop the overlay so it re-initialises
        // against the new one on the next frame.
        ShutdownImGui();
    }
    return result;
}

LRESULT CALLBACK DummyWindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    return DefWindowProcW(window, message, wparam, lparam);
}

bool PatchPresentSlot(void** vtable) {
    DWORD old_protection = 0;
    if (VirtualProtect(vtable, sizeof(void*) * 32, PAGE_READWRITE, &old_protection) == 0) {
        return false;
    }
    void* previous = vtable[kPresentIndex];
    vtable[kPresentIndex] = reinterpret_cast<void*>(&PresentHook);
    FlushInstructionCache(GetCurrentProcess(), vtable, sizeof(void*));
    DWORD ignored = 0;
    VirtualProtect(vtable, sizeof(void*) * 32, old_protection, &ignored);

    g_original_present = reinterpret_cast<PresentFn>(previous);
    return previous != nullptr;
}

// Creates a throwaway device and swap chain: their vtable is the one every
// later swap chain in this process uses.
bool HookD3D11() {
    WNDCLASSEXW window_class = {};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = &DummyWindowProc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = L"PhasmoSDKOverlayWindow";
    RegisterClassExW(&window_class);

    HWND window = CreateWindowExW(0, window_class.lpszClassName, L"PhasmoSDK", WS_OVERLAPPEDWINDOW,
                                  0, 0, 32, 32, nullptr, nullptr, window_class.hInstance, nullptr);
    if (window == nullptr) {
        return false;
    }

    DXGI_SWAP_CHAIN_DESC desc = {};
    desc.BufferCount = 1;
    desc.BufferDesc.Width = 32;
    desc.BufferDesc.Height = 32;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = window;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    IDXGISwapChain* swap_chain = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    const HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc,
        &swap_chain, &device, nullptr, &context);

    bool patched = false;
    if (SUCCEEDED(hr) && swap_chain != nullptr) {
        auto** vtable = *reinterpret_cast<void***>(swap_chain);
        patched = PatchPresentSlot(vtable);
    }

    if (context != nullptr) {
        context->Release();
    }
    if (device != nullptr) {
        device->Release();
    }
    if (swap_chain != nullptr) {
        swap_chain->Release();
    }
    DestroyWindow(window);
    return patched;
}

}  // namespace

bool InstallD3D11Overlay(const std::function<void()>& draw, LogSink log) {
    g_draw = draw;
    g_log = log;
    if (g_original_present != nullptr) {
        return true;
    }
    if (!HookD3D11()) {
        Log("d3d11: could not hook IDXGISwapChain::Present");
        return false;
    }
    Log("d3d11: Present hooked, overlay initialises on the first frame");
    return true;
}

bool InstallMainThreadTick(unsigned interval_ms, const std::function<void()>& tick) {
    if (g_window == nullptr) {
        return false;
    }
    g_tick = tick;
    if (g_previous_window_proc == nullptr) {
        g_previous_window_proc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
            g_window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&TickWindowProc)));
        if (g_previous_window_proc == nullptr) {
            Log("win32: could not subclass the game window");
            return false;
        }
    }
    if (SetTimer(g_window, kTickTimerId, interval_ms, nullptr) == 0) {
        Log("win32: SetTimer failed");
        return false;
    }
    Log("win32: main-thread tick installed on the game window");
    return true;
}

}  // namespace pha::platform

#else

namespace pha::platform {

bool InstallD3D11Overlay(const std::function<void()>&, LogSink) { return false; }
bool InstallMainThreadTick(unsigned, const std::function<void()>&) { return false; }

}  // namespace pha::platform

#endif
