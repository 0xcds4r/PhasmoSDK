// UnityEngine.GameObject.
#pragma once

#include <string>
#include <string_view>

#include "il2cpp/Array.h"
#include "il2cpp/Class.h"
#include "unity/Types.h"
#include "unity/Component.h"
#include "unity/Transform.h"

namespace pha::unity {

class GameObject : public Object {
public:
    GameObject() = default;
    explicit GameObject(Il2CppObject* ptr) : Object(ptr) {}

    static il2cpp::Class StaticClass();

    // Creates a managed GameObject ("new GameObject(name)").
    static GameObject Create(std::string_view name);

    Transform GetTransform() const;
    Transform transform() const { return GetTransform(); }

    bool SetActive(bool value);
    bool activeSelf() const;
    bool activeInHierarchy() const;

    int32_t layer() const;
    bool SetLayer(int32_t layer);

    il2cpp::String GetTag() const;
    std::string tag() const { return GetTag().ToUtf8(); }
    bool SetTag(std::string_view tag);
    bool CompareTag(std::string_view tag) const;

    Object AddComponent(il2cpp::Class type);
    Object GetComponent(il2cpp::Class type) const;
    Object GetComponentInChildren(il2cpp::Class type) const;
    Object GetComponentInParent(il2cpp::Class type) const;
    il2cpp::ArrayView<Il2CppObject*> GetComponents(il2cpp::Class type) const;
    bool TryGetComponent(il2cpp::Class type, Object* out) const;

    template <typename T>
    T AddComponent() {
        return T(AddComponent(T::StaticClass()).raw());
    }

    template <typename T>
    T GetComponent() const {
        return T(GetComponent(T::StaticClass()).raw());
    }

    template <typename T>
    T GetComponentInChildren() const {
        return T(GetComponentInChildren(T::StaticClass()).raw());
    }

    template <typename T>
    T GetComponentInParent() const {
        return T(GetComponentInParent(T::StaticClass()).raw());
    }

    static GameObject Find(std::string_view name);
    static il2cpp::ArrayView<Il2CppObject*> FindGameObjectsWithTag(std::string_view tag);
};

}  // namespace pha::unity
