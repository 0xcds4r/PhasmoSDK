// UnityEngine.Transform.
#pragma once

#include <string_view>

#include "unity/Component.h"
#include "unity/Math.h"

namespace pha::unity {

class Transform : public Component {
public:
    Transform() = delete;

    static il2cpp::Class StaticClass();

    Vector3 position() const;
    // Same as position() but survives a refused call: the getter goes through
    // il2cpp_runtime_invoke and a managed exception returns false. Use it from
    // threads the game did not create.
    bool TryGetPosition(Vector3* out) const;
    bool SetPosition(const Vector3& value);

    Quaternion rotation() const;
    bool SetRotation(const Quaternion& value);

    Vector3 localPosition() const;
    bool SetLocalPosition(const Vector3& value);

    Quaternion localRotation() const;
    bool SetLocalRotation(const Quaternion& value);

    Vector3 localScale() const;
    bool SetLocalScale(const Vector3& value);

    Vector3 lossyScale() const;
    Vector3 eulerAngles() const;
    Vector3 localEulerAngles() const;
    bool SetEulerAngles(const Vector3& value);
    bool SetLocalEulerAngles(const Vector3& value);

    Vector3 forward() const;
    Vector3 right() const;
    Vector3 up() const;

    Matrix4x4 localToWorldMatrix() const;
    Matrix4x4 worldToLocalMatrix() const;

    Transform* GetParent() const;
    bool SetParent(Transform* parent, bool world_position_stays = true);

    int32_t GetChildCount() const;
    Transform* GetChild(int32_t index) const;
    Transform* Find(std::string_view path) const;
    Transform* GetRoot() const;

    int32_t GetSiblingIndex() const;
    bool SetSiblingIndex(int32_t index);
    bool SetAsFirstSibling();

    bool IsChildOf(Transform* parent) const;

    Vector3 TransformPoint(const Vector3& point) const;
    Vector3 InverseTransformPoint(const Vector3& point) const;
    Vector3 TransformDirection(const Vector3& direction) const;
    Vector3 InverseTransformDirection(const Vector3& direction) const;
    Vector3 TransformVector(const Vector3& vector) const;
    Vector3 InverseTransformVector(const Vector3& vector) const;
};

}  // namespace pha::unity
