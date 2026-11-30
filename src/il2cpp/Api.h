// IL2CPP C API bindings.
//
// The game exports the standard il2cpp_* surface from GameAssembly.dll, but
// this particular build does NOT export il2cpp_domain_get() /
// il2cpp_thread_attach(). Both are avoidable:
//
//   * il2cpp_domain_assembly_open() ignores its domain argument (verified by
//     decompiling the export: it tail-calls Assembly::LoadFromName(name)), so
//     nullptr can be passed.
//   * il2cpp_domain_get_assemblies() likewise ignores the domain argument.
//
// See .decompiled/dump/decomp/ for the decompiled exports that established
// this.
#pragma once

#include <cstdint>
#include <string_view>

#include "il2cpp/Types.h"

namespace pha::il2cpp::api {

// Raw function pointer surface, resolved by name from the game module.
struct Bindings {
    const Il2CppImage* (*get_corlib)() = nullptr;

    Il2CppAssembly* (*domain_assembly_open)(void* domain, const char* name) = nullptr;
    Il2CppAssembly** (*domain_get_assemblies)(void* domain, size_t* count) = nullptr;

    Il2CppClass* (*class_from_name)(const Il2CppImage* image, const char* ns, const char* name) = nullptr;
    Il2CppClass* (*class_from_system_type)(Il2CppReflectionType* type) = nullptr;
    Il2CppClass* (*image_get_class)(const Il2CppImage* image, size_t index) = nullptr;
    size_t (*image_get_class_count)(const Il2CppImage* image) = nullptr;

    Il2CppString* (*string_new)(const char* utf8) = nullptr;
    Il2CppString* (*string_new_utf16)(const char16_t* chars, int32_t length) = nullptr;
    const char16_t* (*string_chars)(Il2CppString* string) = nullptr;
    int32_t (*string_length)(Il2CppString* string) = nullptr;

    Il2CppArrayBase* (*array_new)(Il2CppClass* element_class, size_t length) = nullptr;
    Il2CppObject* (*object_new)(Il2CppClass* klass) = nullptr;

    MethodInfo* (*class_get_method_from_name)(Il2CppClass* klass, const char* name, int argc) = nullptr;
    FieldInfo* (*class_get_field_from_name)(Il2CppClass* klass, const char* name) = nullptr;
    void (*field_static_get_value)(FieldInfo* field, void* output) = nullptr;
    void (*field_static_set_value)(FieldInfo* field, void* value) = nullptr;
    void (*field_get_value)(void* obj, FieldInfo* field, void* output) = nullptr;
    void (*field_set_value)(void* obj, FieldInfo* field, void* value) = nullptr;

    Il2CppReflectionType* (*type_get_object)(const Il2CppType* type) = nullptr;
    const char* (*type_get_name)(const Il2CppType* type) = nullptr;

    uint32_t (*gchandle_new)(Il2CppObject* obj, bool pinned) = nullptr;
    void (*gchandle_free)(uint32_t handle) = nullptr;
    Il2CppObject* (*gchandle_get_target)(uint32_t handle) = nullptr;

    void (*gc_disable)() = nullptr;
    void (*gc_enable)() = nullptr;
};

// Resolves the game module and every binding above.
// `module_name` is the DLL the game proxies through ("GameAssembly.dll").
bool Init(std::string_view module_name = "GameAssembly.dll");
bool IsReady();

const Bindings& Get();

// Base address of the game module in this process.
uintptr_t ModuleBase();

// Reads a pointer-sized value at `module_base + rva` from the game image.
template <typename T>
const T* At(uintptr_t rva) {
    return reinterpret_cast<const T*>(ModuleBase() + rva);
}

// Offset of the Il2CppImage* inside Il2CppAssembly, probed once at init.
// Returns -1 when the layout could not be confirmed.
int AssemblyImageOffset();
Il2CppImage* AssemblyImage(const Il2CppAssembly* assembly);

}  // namespace pha::il2cpp::api
