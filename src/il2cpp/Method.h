// MethodInfo handle with a typed invocation helper.
#pragma once

#include <cstddef>
#include <type_traits>
#include <utility>

#include "il2cpp/Types.h"

#if defined(_MSC_VER) && !defined(_WIN64)
#define PHA_IL2CPP_CC __fastcall
#else
#define PHA_IL2CPP_CC
#endif

namespace pha::il2cpp {

class Class;

class Method {
public:
    Method() = default;
    explicit Method(const MethodInfo* info) : m_info(info) {}

    // Finds a method by name. `argc` of -1 matches on name alone.
    static Method Find(const Class& klass, const char* name, int argc = -1);

    const MethodInfo* info() const { return m_info; }
    explicit operator bool() const { return m_info != nullptr; }

    const char* Name() const { return m_info != nullptr ? m_info->name : nullptr; }
    Il2CppClass* Owner() const { return m_info != nullptr ? m_info->klass : nullptr; }
    int ParameterCount() const { return m_info != nullptr ? m_info->parameters_count : 0; }

    // Invokes an instance method. Value-type arguments are passed by value,
    // reference-type arguments as Il2CppObject*.
    //
    // ABI note: IL2CPP returns structs larger than a register through a hidden
    // pointer placed before `this`, which is handled below. This matches the
    // MS x64 ABI the game is built for (and every il2cpp port of it).
    template <typename R, typename... Args>
    R Invoke(void* instance, Args&&... args) const {
        static_assert(!std::is_reference_v<R>, "method results must be values");
        auto* entry = m_info->methodPointer;
        if constexpr (std::is_void_v<R>) {
            using Fn = void(PHA_IL2CPP_CC*)(void*, Args...);
            reinterpret_cast<Fn>(entry)(instance, std::forward<Args>(args)...);
        } else if constexpr (std::is_class_v<R> || std::is_union_v<R>) {
            if constexpr (sizeof(R) <= sizeof(void*)) {
                using Fn = R(PHA_IL2CPP_CC*)(void*, Args...);
                return reinterpret_cast<Fn>(entry)(instance, std::forward<Args>(args)...);
            } else {
                using Fn = void(PHA_IL2CPP_CC*)(R*, void*, Args...);
                R result{};
                reinterpret_cast<Fn>(entry)(&result, instance, std::forward<Args>(args)...);
                return result;
            }
        } else {
            using Fn = R(PHA_IL2CPP_CC*)(void*, Args...);
            return reinterpret_cast<Fn>(entry)(instance, std::forward<Args>(args)...);
        }
    }

    // Invokes a static method.
    template <typename R, typename... Args>
    R InvokeStatic(Args&&... args) const {
        static_assert(!std::is_reference_v<R>, "method results must be values");
        auto* entry = m_info->methodPointer;
        if constexpr (std::is_void_v<R>) {
            using Fn = void(PHA_IL2CPP_CC*)(Args...);
            reinterpret_cast<Fn>(entry)(std::forward<Args>(args)...);
        } else if constexpr (std::is_class_v<R> || std::is_union_v<R>) {
            if constexpr (sizeof(R) <= sizeof(void*)) {
                using Fn = R(PHA_IL2CPP_CC*)(Args...);
                return reinterpret_cast<Fn>(entry)(std::forward<Args>(args)...);
            } else {
                using Fn = void(PHA_IL2CPP_CC*)(R*, Args...);
                R result{};
                reinterpret_cast<Fn>(entry)(&result, std::forward<Args>(args)...);
                return result;
            }
        } else {
            using Fn = R(PHA_IL2CPP_CC*)(Args...);
            return reinterpret_cast<Fn>(entry)(std::forward<Args>(args)...);
        }
    }

    // Invokes through il2cpp_runtime_invoke: managed exceptions are stored in
    // `exception` instead of unwinding into the caller, which would abort the
    // process because our frames have no managed handler. Value-type results
    // come back boxed; use the typed Invoke() when the call cannot throw.
    Il2CppObject* InvokeRaw(void* instance, void** params, Il2CppObject** exception) const;

    // Calls the slot taken from the object's vtable instead of `methodPointer`
    // (used for interface/virtual dispatch after a metadata lookup).
    template <typename R, typename... Args>
    R InvokeVirtual(const VirtualInvokeData& slot, void* instance, Args&&... args) const {
        auto entry = slot.methodPtr != nullptr ? slot.methodPtr : m_info->methodPointer;
        using Fn = R(PHA_IL2CPP_CC*)(void*, Args...);
        if constexpr (std::is_void_v<R>) {
            reinterpret_cast<Fn>(entry)(instance, std::forward<Args>(args)...);
        } else {
            return reinterpret_cast<Fn>(entry)(instance, std::forward<Args>(args)...);
        }
    }

private:
    const MethodInfo* m_info = nullptr;
};

}  // namespace pha::il2cpp
