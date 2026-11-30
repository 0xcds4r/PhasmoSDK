#include "unity/GameObject.h"

#include "il2cpp/Api.h"

namespace pha::unity {
namespace {

Il2CppReflectionType* ReflectionType(const il2cpp::Class& klass) {
    return klass ? klass.TypeObject() : nullptr;
}

}  // namespace

il2cpp::Class GameObject::StaticClass() {
    static const il2cpp::Class klass = il2cpp::Class::Find("UnityEngine.GameObject");
    return klass;
}

GameObject GameObject::Create(std::string_view name) {
    const auto& api = il2cpp::api::Get();
    if (api.object_new == nullptr || !StaticClass()) {
        return {};
    }
    Il2CppObject* object = api.object_new(StaticClass().raw());
    if (object == nullptr) {
        return {};
    }
    static const il2cpp::Method ctor = StaticClass().GetMethod(".ctor", 1);
    if (ctor) {
        il2cpp::String text = il2cpp::String::FromUtf8(name);
        ctor.Invoke<void>(object, text.raw());
    }
    return GameObject(object);
}

Transform GameObject::GetTransform() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_transform", 0);
    return Transform(method ? method.Invoke<Il2CppObject*>(raw()) : nullptr);
}

bool GameObject::SetActive(bool value) {
    static const il2cpp::Method method = StaticClass().GetMethod("SetActive", 1);
    if (!method) {
        return false;
    }
    method.Invoke<void>(raw(), value);
    return true;
}

bool GameObject::activeSelf() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_activeSelf", 0);
    return method ? method.Invoke<bool>(raw()) : false;
}

bool GameObject::activeInHierarchy() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_activeInHierarchy", 0);
    return method ? method.Invoke<bool>(raw()) : false;
}

int32_t GameObject::layer() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_layer", 0);
    return method ? method.Invoke<int32_t>(raw()) : 0;
}

bool GameObject::SetLayer(int32_t layer) {
    static const il2cpp::Method method = StaticClass().GetMethod("set_layer", 1);
    if (!method) {
        return false;
    }
    method.Invoke<void>(raw(), layer);
    return true;
}

il2cpp::String GameObject::GetTag() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_tag", 0);
    return method ? il2cpp::String(method.Invoke<Il2CppString*>(raw())) : il2cpp::String();
}

bool GameObject::SetTag(std::string_view tag) {
    static const il2cpp::Method method = StaticClass().GetMethod("set_tag", 1);
    if (!method) {
        return false;
    }
    il2cpp::String value = il2cpp::String::FromUtf8(tag);
    method.Invoke<void>(raw(), value.raw());
    return true;
}

bool GameObject::CompareTag(std::string_view tag) const {
    static const il2cpp::Method method = StaticClass().GetMethod("CompareTag", 1);
    if (!method) {
        return false;
    }
    il2cpp::String value = il2cpp::String::FromUtf8(tag);
    return method.Invoke<bool>(raw(), value.raw());
}

Object GameObject::AddComponent(il2cpp::Class type) {
    static const il2cpp::Method method = StaticClass().GetMethod("AddComponent", 1);
    Il2CppReflectionType* reflection = ReflectionType(type);
    if (!method || reflection == nullptr) {
        return {};
    }
    return Object(method.Invoke<Il2CppObject*>(raw(), reflection));
}

Object GameObject::GetComponent(il2cpp::Class type) const {
    static const il2cpp::Method method = StaticClass().GetMethod("GetComponent", 1);
    Il2CppReflectionType* reflection = ReflectionType(type);
    if (!method || reflection == nullptr) {
        return {};
    }
    return Object(method.Invoke<Il2CppObject*>(raw(), reflection));
}

Object GameObject::GetComponentInChildren(il2cpp::Class type) const {
    static const il2cpp::Method method = StaticClass().GetMethod("GetComponentInChildren", 1);
    Il2CppReflectionType* reflection = ReflectionType(type);
    if (!method || reflection == nullptr) {
        return {};
    }
    return Object(method.Invoke<Il2CppObject*>(raw(), reflection));
}

Object GameObject::GetComponentInParent(il2cpp::Class type) const {
    static const il2cpp::Method method = StaticClass().GetMethod("GetComponentInParent", 1);
    Il2CppReflectionType* reflection = ReflectionType(type);
    if (!method || reflection == nullptr) {
        return {};
    }
    return Object(method.Invoke<Il2CppObject*>(raw(), reflection));
}

il2cpp::ArrayView<Il2CppObject*> GameObject::GetComponents(il2cpp::Class type) const {
    static const il2cpp::Method method = StaticClass().GetMethod("GetComponents", 1);
    Il2CppReflectionType* reflection = ReflectionType(type);
    if (!method || reflection == nullptr) {
        return {};
    }
    return il2cpp::ArrayView<Il2CppObject*>(
        method.Invoke<Il2CppArray<Il2CppObject*>*>(raw(), reflection));
}

bool GameObject::TryGetComponent(il2cpp::Class type, Object* out) const {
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

GameObject GameObject::Find(std::string_view name) {
    static const il2cpp::Method method = StaticClass().GetMethod("Find", 1);
    if (!method) {
        return {};
    }
    il2cpp::String value = il2cpp::String::FromUtf8(name);
    return GameObject(method.InvokeStatic<Il2CppObject*>(value.raw()));
}

il2cpp::ArrayView<Il2CppObject*> GameObject::FindGameObjectsWithTag(std::string_view tag) {
    static const il2cpp::Method method = StaticClass().GetMethod("FindGameObjectsWithTag", 1);
    if (!method) {
        return {};
    }
    il2cpp::String value = il2cpp::String::FromUtf8(tag);
    return il2cpp::ArrayView<Il2CppObject*>(
        method.InvokeStatic<Il2CppArray<Il2CppObject*>*>(value.raw()));
}

}  // namespace pha::unity
