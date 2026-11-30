// UnityEngine.Camera.
#pragma once

#include "unity/Component.h"
#include "unity/Math.h"
#include "unity/Transform.h"

namespace pha::unity {

class Camera : public Behaviour {
public:
    Camera() = default;
    explicit Camera(Il2CppObject* ptr) : Behaviour(ptr) {}

    static il2cpp::Class StaticClass();

    static Camera main();

    float fieldOfView() const;
    bool SetFieldOfView(float value);
    float depth() const;
    float nearClipPlane() const;
    float farClipPlane() const;
    int32_t pixelWidth() const;
    int32_t pixelHeight() const;

    Vector3 WorldToScreenPoint(const Vector3& world_point) const;
    Vector3 ScreenToWorldPoint(const Vector3& screen_point) const;
    Ray ScreenPointToRay(const Vector3& screen_point) const;
};

}  // namespace pha::unity
