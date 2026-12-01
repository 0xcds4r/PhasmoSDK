// Il2CppClass handle: name/namespace lookup, hierarchy walk, metadata access.
#pragma once

#include <initializer_list>
#include <string>
#include <string_view>

#include "il2cpp/Api.h"
#include "il2cpp/Method.h"
#include "il2cpp/Types.h"

namespace pha::il2cpp {

class Class {
public:
    Class() = default;
    explicit Class(Il2CppClass* klass) : m_klass(klass) {}

    // Resolves "Namespace.Type" (namespace optional) through the game's
    // assemblies and caches the result.
    static Class Find(std::string_view full_name);
    static Class Find(std::string_view ns, std::string_view name);

    // Class of a live managed object.
    static Class Of(const Il2CppObject* object);

    Il2CppClass* raw() const { return m_klass; }
    explicit operator bool() const { return m_klass != nullptr; }

    const char* Name() const { return m_klass != nullptr ? m_klass->_1.name : nullptr; }
    const char* Namespace() const { return m_klass != nullptr ? m_klass->_1.namespaze : nullptr; }
    std::string FullName() const;

    Class Parent() const { return Class(m_klass != nullptr ? m_klass->_1.parent : nullptr); }
    bool IsSubclassOf(const Class& base) const;
    bool IsValueType() const;
    bool IsEnum() const;

    size_t MethodCount() const;
    Method MethodAt(size_t index) const;
    Method GetMethod(const char* name, int argc = -1) const;
    Method GetMethod(std::string_view name, int argc = -1) const;

    // Overload resolution by parameter type names ("UnityEngine.Vector3",
    // "System.Single", "System.Int32", ...). Needed for methods whose runtime
    // overloads share a name and arity (Physics.Raycast is the classic case).
    // A trailing '&' marks a by-ref/out parameter; a leading '*' matches the
    // name suffix instead of the full name.
    Method GetMethodExact(const char* name, std::initializer_list<const char*> paramTypes) const;

    size_t FieldCount() const;
    FieldInfo* FieldAt(size_t index) const;
    FieldInfo* GetField(const char* name) const;

    // First static field whose declared type is `type`. Obfuscated code often
    // keeps a singleton in a private static field with an unreadable name; the
    // type is the only stable part.
    FieldInfo* FindStaticFieldOfType(const Class& type) const;

    // Payload of a value type instance (after klass/monitor header).
    void* UnboxedData(const Il2CppObject* object) const;

    // Managed System.Type object for this class, needed by Unity APIs that
    // take a Type (GetComponent, FindObjectOfType, ...).
    Il2CppReflectionType* TypeObject() const;

    // Static field read/write through the il2cpp field API. Falls back to the
    // class' static field block when the API is unavailable.
    template <typename T>
    T GetStaticField(const char* name) const;

    template <typename T>
    void SetStaticField(const char* name, const T& value) const;

    void* StaticFieldAddress(FieldInfo* field) const;

private:
    Il2CppClass* m_klass = nullptr;
};

template <typename T>
T Class::GetStaticField(const char* name) const {
    T value{};
    FieldInfo* field = GetField(name);
    if (field == nullptr) {
        return value;
    }
    const auto& api = api::Get();
    if (api.field_static_get_value != nullptr) {
        api.field_static_get_value(field, &value);
        return value;
    }
    if (void* address = StaticFieldAddress(field)) {
        value = *reinterpret_cast<const T*>(address);
    }
    return value;
}

template <typename T>
void Class::SetStaticField(const char* name, const T& value) const {
    FieldInfo* field = GetField(name);
    if (field == nullptr) {
        return;
    }
    const auto& api = api::Get();
    if (api.field_static_set_value != nullptr) {
        api.field_static_set_value(field, const_cast<T*>(&value));
        return;
    }
    if (void* address = StaticFieldAddress(field)) {
        *reinterpret_cast<T*>(address) = value;
    }
}

}  // namespace pha::il2cpp
