#include "unity/Physics.h"

namespace pha::unity {

il2cpp::Class Physics::StaticClass() {
    static const il2cpp::Class klass = il2cpp::Class::Find("UnityEngine.Physics");
    return klass;
}

bool Physics::Raycast(const Vector3& origin, const Vector3& direction, float max_distance,
                      int layer_mask, RaycastHit* hit) {
    static const il2cpp::Method method = StaticClass().GetMethodExact(
        "Raycast", {"UnityEngine.Vector3", "UnityEngine.Vector3", "UnityEngine.RaycastHit&",
                    "System.Single", "System.Int32"});
    if (!method || hit == nullptr) {
        return false;
    }
    return method.InvokeStatic<bool>(origin, direction, hit, max_distance, layer_mask);
}

bool Physics::Linecast(const Vector3& start, const Vector3& end, int layer_mask,
                       RaycastHit* hit) {
    static const il2cpp::Method method = StaticClass().GetMethodExact(
        "Linecast", {"UnityEngine.Vector3", "UnityEngine.Vector3", "UnityEngine.RaycastHit&",
                     "System.Int32"});
    if (!method || hit == nullptr) {
        return false;
    }
    return method.InvokeStatic<bool>(start, end, hit, layer_mask);
}

int32_t Physics::OverlapSphereNonAlloc(const Vector3& position, float radius,
                                       il2cpp::ArrayView<Il2CppObject*> results,
                                       int layer_mask) {
    static const il2cpp::Method method = StaticClass().GetMethodExact(
        "OverlapSphereNonAlloc",
        {"UnityEngine.Vector3", "System.Single", "UnityEngine.Collider[]", "System.Int32"});
    if (!method || !results) {
        return 0;
    }
    return method.InvokeStatic<int32_t>(position, radius, results.raw(), layer_mask);
}

bool Physics::Raycast(const Ray& ray, float max_distance, int layer_mask, RaycastHit* hit) {
    static const il2cpp::Method method = StaticClass().GetMethodExact(
        "Raycast", {"UnityEngine.Ray", "UnityEngine.RaycastHit&", "System.Single",
                    "System.Int32"});
    if (!method || hit == nullptr) {
        return false;
    }
    return method.InvokeStatic<bool>(ray, hit, max_distance, layer_mask);
}

}  // namespace pha::unity
