// UnityEngine.Object and friends: real layout classes, not handles.
//
// Each wrapper is the actual managed object layout (header + fields) with
// member functions that dispatch through il2cpp metadata. Game classes
// generated into pha::game inherit from these, so inherited API such as
// GetComponent<T>() works out of the box.
#pragma once

#include <string>
#include <string_view>

#include "il2cpp/Array.h"
#include "il2cpp/Class.h"
#include "il2cpp/String.h"
#include "il2cpp/Types.h"
#include "unity/Types.h"

namespace pha::unity {

class Object {
public:
    // 0x00: Il2CppObject header (klass + monitor)
    Il2CppClass* klass;
    void* monitor;
    // 0x10: UnityEngine.Object::m_CachedPtr
    void* m_CachedPtr;

    Object() = delete;

    static il2cpp::Class StaticClass();

    Il2CppObject* raw() { return reinterpret_cast<Il2CppObject*>(this); }
    const Il2CppObject* raw() const { return reinterpret_cast<const Il2CppObject*>(this); }
    bool IsAlive() const { return klass != nullptr && m_CachedPtr != nullptr; }

    int32_t GetInstanceID() const;
    bool IsNativeObjectAlive() const;

    il2cpp::String GetName() const;
    std::string name() const { return GetName().ToUtf8(); }
    bool SetName(std::string_view name);

    il2cpp::String ToString() const;
    int32_t GetHashCode() const;

    static void Destroy(Object* object);
    static void Destroy(Object* object, float delay);
    static void DestroyImmediate(Object* object);
    static void DontDestroyOnLoad(Object* object);

    static Object* FindObjectOfType(il2cpp::Class type);
    static Object* FindFirstObjectByType(il2cpp::Class type);
    static il2cpp::ArrayView<Il2CppObject*> FindObjectsOfType(il2cpp::Class type);
    static Object* Instantiate(Object* original);
};

// Convenience wrappers for generated game classes:
//   auto* player = unity::FindObjectOfType<game::Player>();
template <typename T>
T* FindObjectOfType() {
    return static_cast<T*>(Object::FindObjectOfType(T::StaticClass()));
}

template <typename T>
T* FindFirstObjectByType() {
    return static_cast<T*>(Object::FindFirstObjectByType(T::StaticClass()));
}

static_assert(sizeof(Object) == 0x18, "UnityEngine.Object layout");
static_assert(offsetof(Object, m_CachedPtr) == 0x10, "Object::m_CachedPtr");

}  // namespace pha::unity
