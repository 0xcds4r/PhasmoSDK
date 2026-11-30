// UnityEngine.Object wrapper: the root of every managed Unity object.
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
    Object() = default;
    explicit Object(Il2CppObject* ptr) : m_ptr(ptr) {}

    static il2cpp::Class StaticClass();

    Il2CppObject* raw() const { return m_ptr; }
    explicit operator bool() const { return m_ptr != nullptr; }
    bool IsAlive() const { return m_ptr != nullptr && m_ptr->klass != nullptr; }

    bool operator==(const Object& other) const { return m_ptr == other.m_ptr; }
    bool operator!=(const Object& other) const { return m_ptr != other.m_ptr; }

    int32_t GetInstanceID() const;
    bool IsNativeObjectAlive() const;

    il2cpp::String GetName() const;
    std::string name() const { return GetName().ToUtf8(); }
    bool SetName(std::string_view name);

    il2cpp::String ToString() const;
    int32_t GetHashCode() const;

    static void Destroy(Object object);
    static void Destroy(Object object, float delay);
    static void DestroyImmediate(Object object);
    static void DontDestroyOnLoad(Object object);

    static Object FindObjectOfType(il2cpp::Class type);
    static Object FindFirstObjectByType(il2cpp::Class type);
    static il2cpp::ArrayView<Il2CppObject*> FindObjectsOfType(il2cpp::Class type);
    static Object Instantiate(Object original);

protected:
    Il2CppObject* m_ptr = nullptr;
};

}  // namespace pha::unity
