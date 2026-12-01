#include "unity/Transform.h"

#include <utility>

#include "il2cpp/Api.h"
#include "il2cpp/Class.h"

namespace pha::unity {
namespace {

// Struct setters take the value through a pointer. The "_Injected" variants
// are preferred because they avoid any dependence on the platform's
// struct-passing ABI.
template <typename... Args>
bool CallInjectedSet(const il2cpp::Class& klass, const char* name, void* self,
                     const Args&... args) {
    static const il2cpp::Method method = klass.GetMethod(name, static_cast<int>(sizeof...(Args)));
    if (!method) {
        return false;
    }
    method.Invoke<void>(self, &args...);
    return true;
}

}  // namespace

il2cpp::Class Transform::StaticClass() {
    static const il2cpp::Class klass = il2cpp::Class::Find("UnityEngine.Transform");
    return klass;
}

bool Transform::TryGetPosition(Vector3* out) const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_position", 0);
    if (out == nullptr || !method) {
        return false;
    }
    Il2CppObject* exception = nullptr;
    Il2CppObject* boxed = method.InvokeRaw(const_cast<Transform*>(this), nullptr, &exception);
    if (boxed == nullptr || exception != nullptr) {
        return false;
    }
    const auto* data = static_cast<const float*>(il2cpp::Class::Of(boxed).UnboxedData(boxed));
    if (data == nullptr) {
        return false;
    }
    out->x = data[0];
    out->y = data[1];
    out->z = data[2];
    return true;
}

Vector3 Transform::position() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_position_Injected", 1);
    if (!method) {
        return {};
    }
    Vector3 result{};
    method.Invoke<void>(const_cast<Transform*>(this), &result);
    return result;
}

bool Transform::SetPosition(const Vector3& value) {
    return CallInjectedSet(StaticClass(), "set_position_Injected", const_cast<Transform*>(this), value);
}

Quaternion Transform::rotation() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_rotation_Injected", 1);
    if (!method) {
        return {};
    }
    Quaternion result{};
    method.Invoke<void>(const_cast<Transform*>(this), &result);
    return result;
}

bool Transform::SetRotation(const Quaternion& value) {
    return CallInjectedSet(StaticClass(), "set_rotation_Injected", const_cast<Transform*>(this), value);
}

Vector3 Transform::localPosition() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_localPosition_Injected", 1);
    if (!method) {
        return {};
    }
    Vector3 result{};
    method.Invoke<void>(const_cast<Transform*>(this), &result);
    return result;
}

bool Transform::SetLocalPosition(const Vector3& value) {
    return CallInjectedSet(StaticClass(), "set_localPosition_Injected", const_cast<Transform*>(this), value);
}

Quaternion Transform::localRotation() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_localRotation_Injected", 1);
    if (!method) {
        return {};
    }
    Quaternion result{};
    method.Invoke<void>(const_cast<Transform*>(this), &result);
    return result;
}

bool Transform::SetLocalRotation(const Quaternion& value) {
    return CallInjectedSet(StaticClass(), "set_localRotation_Injected", const_cast<Transform*>(this), value);
}

Vector3 Transform::localScale() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_localScale_Injected", 1);
    if (!method) {
        return {};
    }
    Vector3 result{};
    method.Invoke<void>(const_cast<Transform*>(this), &result);
    return result;
}

bool Transform::SetLocalScale(const Vector3& value) {
    return CallInjectedSet(StaticClass(), "set_localScale_Injected", const_cast<Transform*>(this), value);
}

Vector3 Transform::lossyScale() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_lossyScale_Injected", 1);
    if (!method) {
        return {};
    }
    Vector3 result{};
    method.Invoke<void>(const_cast<Transform*>(this), &result);
    return result;
}

Vector3 Transform::eulerAngles() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_eulerAngles", 0);
    return method ? method.Invoke<Vector3>(const_cast<Transform*>(this)) : Vector3{};
}

Vector3 Transform::localEulerAngles() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_localEulerAngles", 0);
    return method ? method.Invoke<Vector3>(const_cast<Transform*>(this)) : Vector3{};
}

bool Transform::SetEulerAngles(const Vector3& value) {
    static const il2cpp::Method method = StaticClass().GetMethod("set_eulerAngles", 1);
    if (!method) {
        return false;
    }
    method.Invoke<void>(const_cast<Transform*>(this), value);
    return true;
}

bool Transform::SetLocalEulerAngles(const Vector3& value) {
    static const il2cpp::Method method = StaticClass().GetMethod("set_localEulerAngles", 1);
    if (!method) {
        return false;
    }
    method.Invoke<void>(const_cast<Transform*>(this), value);
    return true;
}

Vector3 Transform::forward() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_forward", 0);
    return method ? method.Invoke<Vector3>(const_cast<Transform*>(this)) : Vector3{};
}

Vector3 Transform::right() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_right", 0);
    return method ? method.Invoke<Vector3>(const_cast<Transform*>(this)) : Vector3{};
}

Vector3 Transform::up() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_up", 0);
    return method ? method.Invoke<Vector3>(const_cast<Transform*>(this)) : Vector3{};
}

Matrix4x4 Transform::localToWorldMatrix() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_localToWorldMatrix_Injected", 1);
    if (!method) {
        return Matrix4x4::Identity();
    }
    Matrix4x4 result{};
    method.Invoke<void>(const_cast<Transform*>(this), &result);
    return result;
}

Matrix4x4 Transform::worldToLocalMatrix() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_worldToLocalMatrix_Injected", 1);
    if (!method) {
        return Matrix4x4::Identity();
    }
    Matrix4x4 result{};
    method.Invoke<void>(const_cast<Transform*>(this), &result);
    return result;
}

Transform* Transform::GetParent() const {
    static const il2cpp::Method method = StaticClass().GetMethod("GetParent", 0);
    return method ? reinterpret_cast<Transform*>(method.Invoke<Il2CppObject*>(const_cast<Transform*>(this))) : nullptr;
}

bool Transform::SetParent(Transform* parent, bool world_position_stays) {
    static const il2cpp::Method method = StaticClass().GetMethod("SetParent", 2);
    if (!method) {
        return false;
    }
    method.Invoke<void>(const_cast<Transform*>(this), parent, world_position_stays);
    return true;
}

int32_t Transform::GetChildCount() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_childCount", 0);
    return method ? method.Invoke<int32_t>(const_cast<Transform*>(this)) : 0;
}

Transform* Transform::GetChild(int32_t index) const {
    static const il2cpp::Method method = StaticClass().GetMethod("GetChild", 1);
    return method ? reinterpret_cast<Transform*>(method.Invoke<Il2CppObject*>(const_cast<Transform*>(this), index)) : nullptr;
}

Transform* Transform::Find(std::string_view path) const {
    static const il2cpp::Method method = StaticClass().GetMethod("Find", 1);
    if (!method) {
        return {};
    }
    il2cpp::String name = il2cpp::String::FromUtf8(path);
    return reinterpret_cast<Transform*>(method.Invoke<Il2CppObject*>(const_cast<Transform*>(this), name.raw()));
}

Transform* Transform::GetRoot() const {
    static const il2cpp::Method method = StaticClass().GetMethod("GetRoot", 0);
    return method ? reinterpret_cast<Transform*>(method.Invoke<Il2CppObject*>(const_cast<Transform*>(this))) : nullptr;
}

int32_t Transform::GetSiblingIndex() const {
    static const il2cpp::Method method = StaticClass().GetMethod("GetSiblingIndex", 0);
    return method ? method.Invoke<int32_t>(const_cast<Transform*>(this)) : 0;
}

bool Transform::SetSiblingIndex(int32_t index) {
    static const il2cpp::Method method = StaticClass().GetMethod("SetSiblingIndex", 1);
    if (!method) {
        return false;
    }
    method.Invoke<void>(const_cast<Transform*>(this), index);
    return true;
}

bool Transform::SetAsFirstSibling() {
    static const il2cpp::Method method = StaticClass().GetMethod("SetAsFirstSibling", 0);
    if (!method) {
        return false;
    }
    method.Invoke<void>(const_cast<Transform*>(this));
    return true;
}

bool Transform::IsChildOf(Transform* parent) const {
    static const il2cpp::Method method = StaticClass().GetMethod("IsChildOf", 1);
    return method ? method.Invoke<bool>(const_cast<Transform*>(this), parent) : false;
}

Vector3 Transform::TransformPoint(const Vector3& point) const {
    static const il2cpp::Method method = StaticClass().GetMethod("TransformPoint_Injected", 2);
    if (!method) {
        return {};
    }
    Vector3 result{};
    method.Invoke<void>(const_cast<Transform*>(this), &point, &result);
    return result;
}

Vector3 Transform::InverseTransformPoint(const Vector3& point) const {
    static const il2cpp::Method method = StaticClass().GetMethod("InverseTransformPoint_Injected", 2);
    if (!method) {
        return {};
    }
    Vector3 result{};
    method.Invoke<void>(const_cast<Transform*>(this), &point, &result);
    return result;
}

Vector3 Transform::TransformDirection(const Vector3& direction) const {
    static const il2cpp::Method method = StaticClass().GetMethod("TransformDirection_Injected", 2);
    if (!method) {
        return {};
    }
    Vector3 result{};
    method.Invoke<void>(const_cast<Transform*>(this), &direction, &result);
    return result;
}

Vector3 Transform::InverseTransformDirection(const Vector3& direction) const {
    static const il2cpp::Method method =
        StaticClass().GetMethod("InverseTransformDirection_Injected", 2);
    if (!method) {
        return {};
    }
    Vector3 result{};
    method.Invoke<void>(const_cast<Transform*>(this), &direction, &result);
    return result;
}

Vector3 Transform::TransformVector(const Vector3& vector) const {
    static const il2cpp::Method method = StaticClass().GetMethod("TransformVector_Injected", 2);
    if (!method) {
        return {};
    }
    Vector3 result{};
    method.Invoke<void>(const_cast<Transform*>(this), &vector, &result);
    return result;
}

Vector3 Transform::InverseTransformVector(const Vector3& vector) const {
    static const il2cpp::Method method = StaticClass().GetMethod("InverseTransformVector_Injected", 2);
    if (!method) {
        return {};
    }
    Vector3 result{};
    method.Invoke<void>(const_cast<Transform*>(this), &vector, &result);
    return result;
}

}  // namespace pha::unity
