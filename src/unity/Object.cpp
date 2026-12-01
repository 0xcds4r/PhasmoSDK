#include "unity/Object.h"

#include "il2cpp/Api.h"

namespace pha::unity {
namespace {

il2cpp::Method Find(il2cpp::Class klass, const char* name, int argc = -1) {
    return klass.GetMethod(name, argc);
}

Il2CppReflectionType* TypeObjectOf(const il2cpp::Class& klass) {
    return klass ? klass.TypeObject() : nullptr;
}

}  // namespace

il2cpp::Class Object::StaticClass() {
    static const il2cpp::Class klass = il2cpp::Class::Find("UnityEngine.Object");
    return klass;
}

int32_t Object::GetInstanceID() const {
    static const il2cpp::Method method = Find(StaticClass(), "GetInstanceID", 0);
    return method ? method.Invoke<int32_t>(const_cast<Object*>(this)) : 0;
}

bool Object::IsNativeObjectAlive() const {
    static const il2cpp::Method method = Find(StaticClass(), "IsNativeObjectAlive", 1);
    return method ? method.InvokeStatic<bool>(const_cast<Object*>(this)) : false;
}

il2cpp::String Object::GetName() const {
    static const il2cpp::Method method = Find(StaticClass(), "get_name", 0);
    return method ? il2cpp::String(method.Invoke<Il2CppString*>(const_cast<Object*>(this)))
                  : il2cpp::String();
}

bool Object::SetName(std::string_view value) {
    static const il2cpp::Method method = Find(StaticClass(), "set_name", 1);
    if (!method) {
        return false;
    }
    il2cpp::String text = il2cpp::String::FromUtf8(value);
    method.Invoke<void>(const_cast<Object*>(this), text.raw());
    return true;
}

il2cpp::String Object::ToString() const {
    static const il2cpp::Method method = Find(StaticClass(), "ToString", 0);
    return method ? il2cpp::String(method.Invoke<Il2CppString*>(const_cast<Object*>(this)))
                  : il2cpp::String();
}

int32_t Object::GetHashCode() const {
    static const il2cpp::Method method = Find(StaticClass(), "GetHashCode", 0);
    return method ? method.Invoke<int32_t>(const_cast<Object*>(this)) : 0;
}

void Object::Destroy(Object* object) {
    static const il2cpp::Method method = Find(StaticClass(), "Destroy", 1);
    if (method) {
        method.InvokeStatic<void>(object);
    }
}

void Object::Destroy(Object* object, float delay) {
    static const il2cpp::Method method = Find(StaticClass(), "Destroy", 2);
    if (method) {
        method.InvokeStatic<void>(object, delay);
    }
}

void Object::DestroyImmediate(Object* object) {
    static const il2cpp::Method method = Find(StaticClass(), "DestroyImmediate", 1);
    if (method) {
        method.InvokeStatic<void>(object);
    }
}

void Object::DontDestroyOnLoad(Object* object) {
    static const il2cpp::Method method = Find(StaticClass(), "DontDestroyOnLoad", 1);
    if (method) {
        method.InvokeStatic<void>(object);
    }
}

Object* Object::FindObjectOfType(il2cpp::Class type) {
    static const il2cpp::Method method = Find(StaticClass(), "FindObjectOfType", 1);
    Il2CppReflectionType* reflection = TypeObjectOf(type);
    if (!method || reflection == nullptr) {
        return nullptr;
    }
    // Unity validates the call and raises managed exceptions (wrong thread,
    // wrong type); a direct methodPointer call would abort instead.
    void* arguments[] = {&reflection};
    Il2CppObject* exception = nullptr;
    Il2CppObject* result = method.InvokeRaw(nullptr, arguments, &exception);
    return exception != nullptr ? nullptr : reinterpret_cast<Object*>(result);
}

Object* Object::FindFirstObjectByType(il2cpp::Class type) {
    static const il2cpp::Method method = Find(StaticClass(), "FindFirstObjectByType", 1);
    Il2CppReflectionType* reflection = TypeObjectOf(type);
    if (!method || reflection == nullptr) {
        return nullptr;
    }
    void* arguments[] = {&reflection};
    Il2CppObject* exception = nullptr;
    Il2CppObject* result = method.InvokeRaw(nullptr, arguments, &exception);
    return exception != nullptr ? nullptr : reinterpret_cast<Object*>(result);
}

il2cpp::ArrayView<Il2CppObject*> Object::FindObjectsOfType(il2cpp::Class type) {
    static const il2cpp::Method method = Find(StaticClass(), "FindObjectsOfType", 1);
    Il2CppReflectionType* reflection = TypeObjectOf(type);
    if (!method || reflection == nullptr) {
        return {};
    }
    return il2cpp::ArrayView<Il2CppObject*>(
        method.InvokeStatic<Il2CppArray<Il2CppObject*>*>(reflection));
}

Object* Object::Instantiate(Object* original) {
    static const il2cpp::Method method = Find(StaticClass(), "Instantiate", 1);
    if (!method) {
        return nullptr;
    }
    return reinterpret_cast<Object*>(method.InvokeStatic<Il2CppObject*>(original));
}

}  // namespace pha::unity
