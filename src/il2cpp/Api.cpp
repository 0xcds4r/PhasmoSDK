#include "il2cpp/Api.h"

#include <array>
#include <csetjmp>
#include <cstring>
#include <string>

#if defined(_WIN32)
#define PHA_WINDOWS 1
#include <windows.h>
#else
#define PHA_WINDOWS 0
#endif

namespace pha::il2cpp::api {
namespace {

Bindings g_bindings;
bool g_ready = false;
uintptr_t g_module_base = 0;
int g_assembly_image_offset = -1;

#if PHA_WINDOWS

void* ResolveExport(HMODULE module, const char* name) {
    return reinterpret_cast<void*>(GetProcAddress(module, name));
}

template <typename Fn>
bool Bind(HMODULE module, const char* name, Fn& slot, bool required = true) {
    slot = reinterpret_cast<Fn>(ResolveExport(module, name));
    return slot != nullptr || !required;
}

// --- image-offset probing ------------------------------------------------
//
// A wrong image pointer must be validated without taking the game down. MSVC's
// __try is unavailable in mingw, so the probe uses a vectored exception
// handler plus setjmp: on an access violation the probe bails out and the next
// candidate offset is tried.
thread_local jmp_buf g_probe_jmp;
thread_local bool g_probing = false;

LONG CALLBACK ProbeExceptionHandler(EXCEPTION_POINTERS* info) {
    if (g_probing && info != nullptr &&
        info->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        g_probing = false;
        longjmp(g_probe_jmp, 1);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

void EnsureProbeHandler() {
    static bool installed = false;
    if (!installed) {
        AddVectoredExceptionHandler(1, &ProbeExceptionHandler);
        installed = true;
    }
}

int ProbeSafely(const Il2CppAssembly* assembly, int offset) {
    if (assembly == nullptr) {
        return 0;
    }

    // Reap the image pointer first: a bogus offset yields a bogus pointer that
    // must be validated without crashing the game.
    const Il2CppImage* image = *reinterpret_cast<const Il2CppImage* const*>(
        reinterpret_cast<const uint8_t*>(assembly) + offset);
    if (image == nullptr) {
        return 0;
    }

    EnsureProbeHandler();
    if (setjmp(g_probe_jmp) != 0) {
        return 0;
    }
    g_probing = true;
    Il2CppClass* result = g_bindings.class_from_name(image, "System", "Object");
    g_probing = false;
    return result != nullptr ? 1 : 0;
}

int ResolveAssemblyImageOffset() {
    Il2CppAssembly* mscorlib = g_bindings.domain_assembly_open(nullptr, "mscorlib.dll");
    if (mscorlib == nullptr) {
        return -1;
    }

    // Standard layout has Il2CppImage* first; recent Unity versions keep a
    // different header, so a handful of offsets are probed. Each probe is
    // SEH-guarded and validated by resolving System.Object from the candidate.
    static constexpr std::array<int, 5> kCandidates = {0x00, 0x08, 0x10, 0x18, 0x20};
    for (int offset : kCandidates) {
        if (ProbeSafely(mscorlib, offset) != 0) {
            return offset;
        }
    }
    return -1;
}

#else  // !PHA_WINDOWS

[[maybe_unused]] void* ResolveExport(void*, const char*) { return nullptr; }
template <typename Fn>
bool Bind(void*, const char*, Fn&, bool = true) {
    return false;
}
[[maybe_unused]] int ResolveAssemblyImageOffset() { return -1; }

#endif  // PHA_WINDOWS

}  // namespace

bool Init(std::string_view module_name) {
    if (g_ready) {
        return true;
    }
#if !PHA_WINDOWS
    (void)module_name;
    return false;
#else
    std::string name(module_name);
    HMODULE module = GetModuleHandleA(name.c_str());
    if (module == nullptr) {
        return false;
    }
    g_module_base = reinterpret_cast<uintptr_t>(module);

    Bind(module, "il2cpp_get_corlib", g_bindings.get_corlib, false);

    Bind(module, "il2cpp_domain_get", g_bindings.domain_get, false);
    Bind(module, "il2cpp_thread_attach", g_bindings.thread_attach, false);
    Bind(module, "il2cpp_thread_detach", g_bindings.thread_detach, false);

    Bind(module, "il2cpp_domain_assembly_open", g_bindings.domain_assembly_open);
    Bind(module, "il2cpp_domain_get_assemblies", g_bindings.domain_get_assemblies);

    Bind(module, "il2cpp_class_from_name", g_bindings.class_from_name);
    Bind(module, "il2cpp_class_from_system_type", g_bindings.class_from_system_type);
    Bind(module, "il2cpp_image_get_class", g_bindings.image_get_class);
    Bind(module, "il2cpp_image_get_class_count", g_bindings.image_get_class_count);

    Bind(module, "il2cpp_string_new", g_bindings.string_new);
    Bind(module, "il2cpp_string_new_utf16", g_bindings.string_new_utf16);
    Bind(module, "il2cpp_string_chars", g_bindings.string_chars);
    Bind(module, "il2cpp_string_length", g_bindings.string_length);

    Bind(module, "il2cpp_array_new", g_bindings.array_new);
    Bind(module, "il2cpp_object_new", g_bindings.object_new);

    Bind(module, "il2cpp_class_get_method_from_name", g_bindings.class_get_method_from_name);
    Bind(module, "il2cpp_class_get_methods", g_bindings.class_get_methods, false);
    Bind(module, "il2cpp_class_get_fields", g_bindings.class_get_fields, false);
    Bind(module, "il2cpp_runtime_invoke", g_bindings.runtime_invoke, false);
    Bind(module, "il2cpp_object_get_class", g_bindings.object_get_class, false);
    Bind(module, "il2cpp_class_get_name", g_bindings.class_get_name, false);
    Bind(module, "il2cpp_class_get_field_from_name", g_bindings.class_get_field_from_name);
    Bind(module, "il2cpp_field_static_get_value", g_bindings.field_static_get_value, false);
    Bind(module, "il2cpp_field_static_set_value", g_bindings.field_static_set_value, false);
    Bind(module, "il2cpp_field_get_value", g_bindings.field_get_value, false);
    Bind(module, "il2cpp_field_set_value", g_bindings.field_set_value, false);

    Bind(module, "il2cpp_type_get_object", g_bindings.type_get_object, false);
    Bind(module, "il2cpp_type_get_name", g_bindings.type_get_name, false);

    Bind(module, "il2cpp_gchandle_new", g_bindings.gchandle_new, false);
    Bind(module, "il2cpp_gchandle_free", g_bindings.gchandle_free, false);
    Bind(module, "il2cpp_gchandle_get_target", g_bindings.gchandle_get_target, false);

    Bind(module, "il2cpp_gc_disable", g_bindings.gc_disable, false);
    Bind(module, "il2cpp_gc_enable", g_bindings.gc_enable, false);

    if (g_bindings.class_from_name == nullptr || g_bindings.domain_assembly_open == nullptr) {
        return false;
    }

    // Attach before touching any assembly: the probing below calls into the
    // runtime (il2cpp_class_from_name), and doing that from an unattached
    // thread corrupts the runtime - the damage shows up later as a scene that
    // never loads. PhasmoHook attaches first for the same reason.
    ThreadAttach();

    g_assembly_image_offset = ResolveAssemblyImageOffset();
    g_ready = true;
    return true;
#endif
}

bool IsReady() { return g_ready; }

bool HasThreadApi() {
    return g_bindings.domain_get != nullptr && g_bindings.thread_attach != nullptr;
}

void ThreadDetach() {
#if PHA_WINDOWS
    static thread_local bool attached = false;
    (void)attached;
    if (g_bindings.thread_detach == nullptr) {
        return;
    }
    void* domain = Domain();
    if (domain != nullptr) {
        g_bindings.thread_detach(domain);
    }
#endif
}

void* Domain() {
#if PHA_WINDOWS
    static void* domain = nullptr;
    if (domain != nullptr) {
        return domain;
    }
    if (g_bindings.domain_get == nullptr) {
        return nullptr;
    }
    domain = g_bindings.domain_get();
    return domain;
#else
    return nullptr;
#endif
}

void ThreadAttach() {
#if PHA_WINDOWS
    static thread_local bool attached = false;
    if (attached || g_bindings.thread_attach == nullptr) {
        return;
    }
    void* domain = Domain();
    if (domain == nullptr) {
        return;
    }
    g_bindings.thread_attach(domain);
    attached = true;
#endif
}

const Bindings& Get() { return g_bindings; }

uintptr_t ModuleBase() { return g_module_base; }

int AssemblyImageOffset() { return g_assembly_image_offset; }

Il2CppImage* AssemblyImage(const Il2CppAssembly* assembly) {
    if (assembly == nullptr || g_assembly_image_offset < 0) {
        return nullptr;
    }
    return *reinterpret_cast<Il2CppImage* const*>(
        reinterpret_cast<const uint8_t*>(assembly) + g_assembly_image_offset);
}

}  // namespace pha::il2cpp::api
