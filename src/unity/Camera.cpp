#include "unity/Camera.h"

namespace pha::unity {
namespace {

template <typename R>
R Injected(const char* name, Il2CppObject* self) {
    static const il2cpp::Method method = Camera::StaticClass().GetMethod(name, 1);
    if (!method) {
        return R{};
    }
    R result{};
    method.Invoke<void>(self, &result);
    return result;
}

}  // namespace

il2cpp::Class Camera::StaticClass() {
    static const il2cpp::Class klass = il2cpp::Class::Find("UnityEngine.Camera");
    return klass;
}

Camera* Camera::main() {
    static const il2cpp::Method method = StaticClass().GetMethod("get_main", 0);
    return method ? reinterpret_cast<Camera*>(method.InvokeStatic<Il2CppObject*>()) : nullptr;
}

float Camera::fieldOfView() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_fieldOfView", 0);
    return method ? method.Invoke<float>(const_cast<Camera*>(this)) : 0.0f;
}

bool Camera::SetFieldOfView(float value) {
    static const il2cpp::Method method = StaticClass().GetMethod("set_fieldOfView", 1);
    if (!method) {
        return false;
    }
    method.Invoke<void>(const_cast<Camera*>(this), value);
    return true;
}

float Camera::depth() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_depth", 0);
    return method ? method.Invoke<float>(const_cast<Camera*>(this)) : 0.0f;
}

float Camera::nearClipPlane() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_nearClipPlane", 0);
    return method ? method.Invoke<float>(const_cast<Camera*>(this)) : 0.0f;
}

float Camera::farClipPlane() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_farClipPlane", 0);
    return method ? method.Invoke<float>(const_cast<Camera*>(this)) : 0.0f;
}

int32_t Camera::pixelWidth() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_pixelWidth", 0);
    return method ? method.Invoke<int32_t>(const_cast<Camera*>(this)) : 0;
}

int32_t Camera::pixelHeight() const {
    static const il2cpp::Method method = StaticClass().GetMethod("get_pixelHeight", 0);
    return method ? method.Invoke<int32_t>(const_cast<Camera*>(this)) : 0;
}

Vector3 Camera::WorldToScreenPoint(const Vector3& world_point) const {
    static const il2cpp::Method method = StaticClass().GetMethod("WorldToScreenPoint_Injected", 2);
    if (!method) {
        return {};
    }
    Vector3 result{};
    method.Invoke<void>(const_cast<Camera*>(this), &world_point, &result);
    return result;
}

Vector3 Camera::ScreenToWorldPoint(const Vector3& screen_point) const {
    static const il2cpp::Method method = StaticClass().GetMethod("ScreenToWorldPoint_Injected", 2);
    if (!method) {
        return {};
    }
    Vector3 result{};
    method.Invoke<void>(const_cast<Camera*>(this), &screen_point, &result);
    return result;
}

Ray Camera::ScreenPointToRay(const Vector3& screen_point) const {
    static const il2cpp::Method method = StaticClass().GetMethod("ScreenPointToRay_Injected", 2);
    if (!method) {
        return {};
    }
    Ray result{};
    method.Invoke<void>(const_cast<Camera*>(this), &screen_point, &result);
    return result;
}

}  // namespace pha::unity
