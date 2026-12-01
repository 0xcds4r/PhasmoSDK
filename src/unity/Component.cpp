#include "unity/Component.h"

#include "il2cpp/Api.h"
#include "unity/GameObject.h"
#include "unity/Transform.h"

namespace pha::unity {
namespace {

Il2CppReflectionType* ReflectionType(const il2cpp::Class& klass) {
    return klass ? klass.TypeObject() : nullptr;
}

}  // namespace

il2cpp::Class Component::StaticClass() {
    static const il2cpp::Class klass = il2cpp::Class::Find("UnityEngine.Component");
    return klass;
}

Transform* Component::GetTransform() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_transform", 0);
    return method ? reinterpret_cast<Transform*>(method.Invoke<Il2CppObject*>(const_cast<Component*>(this)))
                  : nullptr;
}

Transform* Component::TryGetTransform() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_transform", 0);
    if (!method) {
        return nullptr;
    }
    Il2CppObject* exception = nullptr;
    Il2CppObject* result = method.InvokeRaw(const_cast<Component*>(this), nullptr, &exception);
    return exception != nullptr ? nullptr : reinterpret_cast<Transform*>(result);
}

GameObject* Component::GetGameObject() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_gameObject", 0);
    return method ? reinterpret_cast<GameObject*>(method.Invoke<Il2CppObject*>(const_cast<Component*>(this)))
                  : nullptr;
}

il2cpp::String Component::GetTag() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_tag", 0);
    return method ? il2cpp::String(method.Invoke<Il2CppString*>(const_cast<Component*>(this)))
                  : il2cpp::String();
}

bool Component::SetTag(std::string_view tag) {
    static const il2cpp::Method method = StaticClass().GetMethod("set_tag", 1);
    if (!method) {
        return false;
    }
    il2cpp::String value = il2cpp::String::FromUtf8(tag);
    method.Invoke<void>(const_cast<Component*>(this), value.raw());
    return true;
}

bool Component::CompareTag(std::string_view tag) const {
    static const il2cpp::Method method = StaticClass().GetMethod("CompareTag", 1);
    if (!method) {
        return false;
    }
    il2cpp::String value = il2cpp::String::FromUtf8(tag);
    return method.Invoke<bool>(const_cast<Component*>(this), value.raw());
}

Object* Component::GetComponent(il2cpp::Class type) const {
    static const il2cpp::Method method = StaticClass().GetMethod("GetComponent", 1);
    Il2CppReflectionType* reflection = ReflectionType(type);
    if (!method || reflection == nullptr) {
        return nullptr;
    }
    // Unity raises managed exceptions here (missing type, wrong thread). A
    // direct methodPointer call would abort the process, so the call goes
    // through il2cpp_runtime_invoke with the exception captured.
    void* arguments[] = {&reflection};
    Il2CppObject* exception = nullptr;
    Il2CppObject* result = method.InvokeRaw(const_cast<Component*>(this), arguments, &exception);
    return exception != nullptr ? nullptr : reinterpret_cast<Object*>(result);
}

Object* Component::GetComponentInChildren(il2cpp::Class type) const {
    static const il2cpp::Method method = StaticClass().GetMethod("GetComponentInChildren", 1);
    Il2CppReflectionType* reflection = ReflectionType(type);
    if (!method || reflection == nullptr) {
        return nullptr;
    }
    return reinterpret_cast<Object*>(method.Invoke<Il2CppObject*>(const_cast<Component*>(this), reflection));
}

Object* Component::GetComponentInParent(il2cpp::Class type) const {
    static const il2cpp::Method method = StaticClass().GetMethod("GetComponentInParent", 1);
    Il2CppReflectionType* reflection = ReflectionType(type);
    if (!method || reflection == nullptr) {
        return nullptr;
    }
    void* arguments[] = {&reflection};
    Il2CppObject* exception = nullptr;
    Il2CppObject* result = method.InvokeRaw(const_cast<Component*>(this), arguments, &exception);
    return exception != nullptr ? nullptr : reinterpret_cast<Object*>(result);
}

il2cpp::ArrayView<Il2CppObject*> Component::GetComponents(il2cpp::Class type) const {
    static const il2cpp::Method method = StaticClass().GetMethod("GetComponents", 1);
    Il2CppReflectionType* reflection = ReflectionType(type);
    if (!method || reflection == nullptr) {
        return {};
    }
    return il2cpp::ArrayView<Il2CppObject*>(
        method.Invoke<Il2CppArray<Il2CppObject*>*>(const_cast<Component*>(this), reflection));
}

bool Component::TryGetComponent(il2cpp::Class type, Object** out) const {
    static const il2cpp::Method method = StaticClass().GetMethod("TryGetComponent", 2);
    Il2CppReflectionType* reflection = ReflectionType(type);
    if (!method || reflection == nullptr) {
        return false;
    }
    Il2CppObject* result = nullptr;
    const bool found = method.Invoke<bool>(const_cast<Component*>(this), reflection, &result);
    if (found && out != nullptr) {
        *out = reinterpret_cast<Object*>(result);
    }
    return found;
}

il2cpp::Class Behaviour::StaticClass() {
    static const il2cpp::Class klass = il2cpp::Class::Find("UnityEngine.Behaviour");
    return klass;
}

bool Behaviour::enabled() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_enabled", 0);
    return method ? method.Invoke<bool>(const_cast<Behaviour*>(this)) : false;
}

bool Behaviour::SetEnabled(bool value) {
    static const il2cpp::Method method = StaticClass().GetMethod("set_enabled", 1);
    if (!method) {
        return false;
    }
    method.Invoke<void>(const_cast<Behaviour*>(this), value);
    return true;
}

bool Behaviour::isActiveAndEnabled() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_isActiveAndEnabled", 0);
    return method ? method.Invoke<bool>(const_cast<Behaviour*>(this)) : false;
}

il2cpp::Class MonoBehaviour::StaticClass() {
    static const il2cpp::Class klass = il2cpp::Class::Find("UnityEngine.MonoBehaviour");
    return klass;
}

void MonoBehaviour::Invoke(std::string_view method_name, float time) {
    static const il2cpp::Method method = StaticClass().GetMethod("Invoke", 2);
    if (!method) {
        return;
    }
    il2cpp::String name = il2cpp::String::FromUtf8(method_name);
    method.Invoke<void>(this, name.raw(), time);
}

void MonoBehaviour::InvokeRepeating(std::string_view method_name, float time, float repeat_rate) {
    static const il2cpp::Method method = StaticClass().GetMethod("InvokeRepeating", 3);
    if (!method) {
        return;
    }
    il2cpp::String name = il2cpp::String::FromUtf8(method_name);
    method.Invoke<void>(this, name.raw(), time, repeat_rate);
}

void MonoBehaviour::CancelInvoke() {
    static const il2cpp::Method method = StaticClass().GetMethod("CancelInvoke", 0);
    if (method) {
        method.Invoke<void>(this);
    }
}

void MonoBehaviour::CancelInvoke(std::string_view method_name) {
    static const il2cpp::Method method = StaticClass().GetMethod("CancelInvoke", 1);
    if (!method) {
        return;
    }
    il2cpp::String name = il2cpp::String::FromUtf8(method_name);
    method.Invoke<void>(this, name.raw());
}

bool MonoBehaviour::IsInvoking() {
    static const il2cpp::Method method = StaticClass().GetMethod("IsInvoking", 0);
    return method ? method.Invoke<bool>(this) : false;
}

bool MonoBehaviour::IsInvoking(std::string_view method_name) {
    static const il2cpp::Method method = StaticClass().GetMethod("IsInvoking", 1);
    if (!method) {
        return false;
    }
    il2cpp::String name = il2cpp::String::FromUtf8(method_name);
    return method.Invoke<bool>(this, name.raw());
}

void MonoBehaviour::StopAllCoroutines() {
    static const il2cpp::Method method = StaticClass().GetMethod("StopAllCoroutines", 0);
    if (method) {
        method.Invoke<void>(this);
    }
}

il2cpp::String MonoBehaviour::GetScriptClassName() const {
    static const il2cpp::Method method = StaticClass().GetMethod("GetScriptClassName", 0);
    return method ? il2cpp::String(method.Invoke<Il2CppString*>(const_cast<MonoBehaviour*>(this)))
                  : il2cpp::String();
}

}  // namespace pha::unity
