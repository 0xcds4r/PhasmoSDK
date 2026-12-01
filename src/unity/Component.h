// UnityEngine.Component / Behaviour / MonoBehaviour.
#pragma once

#include <string>
#include <string_view>

#include "il2cpp/Array.h"
#include "il2cpp/Class.h"
#include "unity/Object.h"

namespace pha::unity {

class GameObject;
class Transform;

class Component : public Object {
public:
    Component() = delete;

    static il2cpp::Class StaticClass();

    Transform* GetTransform() const;
    // Exception-safe variant: returns nullptr when the managed getter refuses
    // (e.g. called from a thread the game does not own).
    Transform* TryGetTransform() const;
    GameObject* GetGameObject() const;

    il2cpp::String GetTag() const;
    std::string tag() const { return GetTag().ToUtf8(); }
    bool SetTag(std::string_view tag);
    bool CompareTag(std::string_view tag) const;

    Object* GetComponent(il2cpp::Class type) const;
    Object* GetComponentInChildren(il2cpp::Class type) const;
    Object* GetComponentInParent(il2cpp::Class type) const;
    il2cpp::ArrayView<Il2CppObject*> GetComponents(il2cpp::Class type) const;
    bool TryGetComponent(il2cpp::Class type, Object** out) const;

    template <typename T>
    T* GetComponent() const {
        return static_cast<T*>(GetComponent(T::StaticClass()));
    }

    template <typename T>
    T* GetComponentInChildren() const {
        return static_cast<T*>(GetComponentInChildren(T::StaticClass()));
    }

    template <typename T>
    T* GetComponentInParent() const {
        return static_cast<T*>(GetComponentInParent(T::StaticClass()));
    }
};

class Behaviour : public Component {
public:
    Behaviour() = delete;

    static il2cpp::Class StaticClass();

    bool enabled() const;
    bool SetEnabled(bool value);
    bool isActiveAndEnabled() const;
};

class MonoBehaviour : public Behaviour {
public:
    // 0x18: CancellationTokenSource created lazily by Unity.
    void* m_CancellationTokenSource;

    MonoBehaviour() = delete;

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

static_assert(sizeof(Component) == 0x18, "Component layout");
static_assert(sizeof(Behaviour) == 0x18, "Behaviour layout");
static_assert(sizeof(MonoBehaviour) == 0x20, "MonoBehaviour layout");
static_assert(offsetof(MonoBehaviour, m_CancellationTokenSource) == 0x18, "MonoBehaviour field");

}  // namespace pha::unity
