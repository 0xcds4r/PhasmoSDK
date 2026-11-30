// UnityEngine.Component / Behaviour / MonoBehaviour.
#pragma once

#include <string>
#include <string_view>

#include "il2cpp/Array.h"
#include "il2cpp/Class.h"
#include "unity/Types.h"
#include "unity/Object.h"

namespace pha::unity {

class GameObject;
class Transform;

class Component : public Object {
public:
    Component() = default;
    explicit Component(Il2CppObject* ptr) : Object(ptr) {}

    static il2cpp::Class StaticClass();

    Transform GetTransform() const;
    GameObject GetGameObject() const;

    il2cpp::String GetTag() const;
    std::string tag() const { return GetTag().ToUtf8(); }
    bool SetTag(std::string_view tag);
    bool CompareTag(std::string_view tag) const;

    Object GetComponent(il2cpp::Class type) const;
    Object GetComponentInChildren(il2cpp::Class type) const;
    Object GetComponentInParent(il2cpp::Class type) const;
    il2cpp::ArrayView<Il2CppObject*> GetComponents(il2cpp::Class type) const;
    bool TryGetComponent(il2cpp::Class type, Object* out) const;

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
};

class Behaviour : public Component {
public:
    Behaviour() = default;
    explicit Behaviour(Il2CppObject* ptr) : Component(ptr) {}

    static il2cpp::Class StaticClass();

    bool enabled() const;
    bool SetEnabled(bool value);
    bool isActiveAndEnabled() const;
};

class MonoBehaviour : public Behaviour {
public:
    MonoBehaviour() = default;
    explicit MonoBehaviour(Il2CppObject* ptr) : Behaviour(ptr) {}

    static il2cpp::Class StaticClass();

    void Invoke(std::string_view method_name, float time);
    void InvokeRepeating(std::string_view method_name, float time, float repeat_rate);
    void CancelInvoke();
    void CancelInvoke(std::string_view method_name);
    bool IsInvoking();
    bool IsInvoking(std::string_view method_name);
    void StopAllCoroutines();
    il2cpp::String GetScriptClassName() const;
};

}  // namespace pha::unity
