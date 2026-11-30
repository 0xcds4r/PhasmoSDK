// Non-owning view over a managed array, plus array creation.
#pragma once

#include <cstddef>

#include "il2cpp/Api.h"
#include "il2cpp/Class.h"
#include "il2cpp/Types.h"

namespace pha::il2cpp {

template <typename T>
class ArrayView {
public:
    ArrayView() = default;
    explicit ArrayView(Il2CppArray<T>* array) : m_array(array) {}

    Il2CppArray<T>* raw() const { return m_array; }
    explicit operator bool() const { return m_array != nullptr; }

    size_t Size() const { return m_array != nullptr ? m_array->max_length : 0; }
    bool empty() const { return Size() == 0; }

    T& operator[](size_t index) { return m_array->items[index]; }
    const T& operator[](size_t index) const { return m_array->items[index]; }

    T* begin() { return m_array != nullptr ? m_array->items : nullptr; }
    T* end() { return m_array != nullptr ? m_array->items + m_array->max_length : nullptr; }
    const T* begin() const { return m_array != nullptr ? m_array->items : nullptr; }
    const T* end() const { return m_array != nullptr ? m_array->items + m_array->max_length : nullptr; }

private:
    Il2CppArray<T>* m_array = nullptr;
};

// Allocates a managed array of `klass` elements. For reference element types
// pass the element class (e.g. Class::Find("UnityEngine.GameObject")).
inline ArrayView<Il2CppObject*> NewArray(const Class& element_class, size_t length) {
    const auto& api = api::Get();
    if (!element_class || api.array_new == nullptr) {
        return {};
    }
    return ArrayView<Il2CppObject*>(
        static_cast<Il2CppArray<Il2CppObject*>*>(api.array_new(element_class.raw(), length)));
}

}  // namespace pha::il2cpp
