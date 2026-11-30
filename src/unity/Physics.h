// UnityEngine.Physics queries.
//
// Physics has many same-arity overloads, so these use exact parameter-type
// matching instead of name+arity. If the game build does not match, the
// lookups fail and the queries report "no hit" rather than calling the wrong
// overload.
#pragma once

#include "il2cpp/Array.h"
#include "il2cpp/Class.h"
#include "unity/Math.h"
#include "unity/Types.h"

namespace pha::unity {

class Collider;

class Physics {
public:
    static il2cpp::Class StaticClass();

    // Raycast(Vector3 origin, Vector3 direction, out RaycastHit hit, float max,
    //         int layerMask)
    static bool Raycast(const Vector3& origin, const Vector3& direction, float max_distance,
                        int layer_mask, RaycastHit* hit);

    // Linecast(Vector3 start, Vector3 end, out RaycastHit hit, int layerMask)
    static bool Linecast(const Vector3& start, const Vector3& end, int layer_mask,
                         RaycastHit* hit);

    // OverlapSphereNonAlloc(Vector3 position, float radius, Collider[] results,
    //                      int layerMask)
    static int32_t OverlapSphereNonAlloc(const Vector3& position, float radius,
                                         il2cpp::ArrayView<Il2CppObject*> results,
                                         int layer_mask);

    // Raycast(Ray ray, out RaycastHit hit, float max, int layerMask)
    static bool Raycast(const Ray& ray, float max_distance, int layer_mask, RaycastHit* hit);
};

}  // namespace pha::unity
