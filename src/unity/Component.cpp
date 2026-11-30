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

Transform Component::GetTransform() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_transform", 0);
    return Transform(method ? method.Invoke<Il2CppObject*>(raw()) : nullptr);
}

GameObject Component::GetGameObject() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_gameObject", 0);
    return GameObject(method ? method.Invoke<Il2CppObject*>(raw()) : nullptr);
}

il2cpp::String Component::GetTag() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_tag", 0);
    return method ? il2cpp::String(method.Invoke<Il2CppString*>(raw())) : il2cpp::String();
}

bool Component::SetTag(std::string_view tag) {
    static const il2cpp::Method method = StaticClass().GetMethod("set_tag", 1);
    if (!method) {
        return false;
    }
    il2cpp::String value = il2cpp::String::FromUtf8(tag);
    method.Invoke<void>(raw(), value.raw());
    return true;
}

bool Component::CompareTag(std::string_view tag) const {
    static const il2cpp::Method method = StaticClass().GetMethod("CompareTag", 1);
    if (!method) {
        return false;
    }
    il2cpp::String value = il2cpp::String::FromUtf8(tag);
    return method.Invoke<bool>(raw(), value.raw());
}

Object Component::GetComponent(il2cpp::Class type) const {
    static const il2cpp::Method method = StaticClass().GetMethod("GetComponent", 1);
    Il2CppReflectionType* reflection = ReflectionType(type);
    if (!method || reflection == nullptr) {
        return {};
    }
    return Object(method.Invoke<Il2CppObject*>(raw(), reflection));
}

Object Component::GetComponentInChildren(il2cpp::Class type) const {
    static const il2cpp::Method method = StaticClass().GetMethod("GetComponentInChildren", 1);
    Il2CppReflectionType* reflection = ReflectionType(type);
    if (!method || reflection == nullptr) {
        return {};
    }
    return Object(method.Invoke<Il2CppObject*>(raw(), reflection));
}

Object Component::GetComponentInParent(il2cpp::Class type) const {
    static const il2cpp::Method method = StaticClass().GetMethod("GetComponentInParent", 1);
    Il2CppReflectionType* reflection = ReflectionType(type);
    if (!method || reflection == nullptr) {
        return {};
    }
    return Object(method.Invoke<Il2CppObject*>(raw(), reflection));
}

il2cpp::ArrayView<Il2CppObject*> Component::GetComponents(il2cpp::Class type) const {
    static const il2cpp::Method method = StaticClass().GetMethod("GetComponents", 1);
    Il2CppReflectionType* reflection = ReflectionType(type);
    if (!method || reflection == nullptr) {
        return {};
    }
    return il2cpp::ArrayView<Il2CppObject*>(
        method.Invoke<Il2CppArray<Il2CppObject*>*>(raw(), reflection));
}

bool Component::TryGetComponent(il2cpp::Class type, Object* out) const {
    static const il2cpp::Method method = StaticClass().GetMethod("TryGetComponent", 2);
    Il2CppReflectionType* reflection = ReflectionType(type);
    if (!method || reflection == nullptr) {
        return false;
    }
    Il2CppObject* result = nullptr;
    const bool found = method.Invoke<bool>(raw(), reflection, &result);
    if (found && out != nullptr) {
        *out = Object(result);
    }
    return found;
}

il2cpp::Class Behaviour::StaticClass() {
    static const il2cpp::Class klass = il2cpp::Class::Find("UnityEngine.Behaviour");
    return klass;
}

bool Behaviour::enabled() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_enabled", 0);
    return method ? method.Invoke<bool>(raw()) : false;
}

bool Behaviour::SetEnabled(bool value) {
    static const il2cpp::Method method = StaticClass().GetMethod("set_enabled", 1);
    if (!method) {
        return false;
    }
    method.Invoke<void>(raw(), value);
    return true;
}

bool Behaviour::isActiveAndEnabled() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_isActiveAndEnabled", 0);
    return method ? method.Invoke<bool>(raw()) : false;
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
    method.Invoke<void>(raw(), name.raw(), time);
}

void MonoBehaviour::InvokeRepeating(std::string_view method_name, float time, float repeat_rate) {
    static const il2cpp::Method method = StaticClass().GetMethod("InvokeRepeating", 3);
    if (!method) {
        return;
    }
    il2cpp::String name = il2cpp::String::FromUtf8(method_name);
    method.Invoke<void>(raw(), name.raw(), time, repeat_rate);
}

void MonoBehaviour::CancelInvoke() {
    static const il2cpp::Method method = StaticClass().GetMethod("CancelInvoke", 0);
    if (method) {
        method.Invoke<void>(raw());
    }
}

void MonoBehaviour::CancelInvoke(std::string_view method_name) {
    static const il2cpp::Method method = StaticClass().GetMethod("CancelInvoke", 1);
    if (!method) {
        return;
    }
    il2cpp::String name = il2cpp::String::FromUtf8(method_name);
    method.Invoke<void>(raw(), name.raw());
}

bool MonoBehaviour::IsInvoking() {
    static const il2cpp::Method method = StaticClass().GetMethod("IsInvoking", 0);
    return method ? method.Invoke<bool>(raw()) : false;
}

bool MonoBehaviour::IsInvoking(std::string_view method_name) {
    static const il2cpp::Method method = StaticClass().GetMethod("IsInvoking", 1);
    if (!method) {
        return false;
    }
    il2cpp::String name = il2cpp::String::FromUtf8(method_name);
    return method.Invoke<bool>(raw(), name.raw());
}

void MonoBehaviour::StopAllCoroutines() {
    static const il2cpp::Method method = StaticClass().GetMethod("StopAllCoroutines", 0);
    if (method) {
        method.Invoke<void>(raw());
    }
}

il2cpp::String MonoBehaviour::GetScriptClassName() const {
    static const il2cpp::Method method = StaticClass().GetMethod("GetScriptClassName", 0);
    return method ? il2cpp::String(method.Invoke<Il2CppString*>(raw())) : il2cpp::String();
}

}  // namespace pha::unity
