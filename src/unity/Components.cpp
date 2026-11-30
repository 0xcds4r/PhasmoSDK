#include "unity/Components.h"

#include "unity/Detail.h"

namespace pha::unity {
il2cpp::Class Renderer::StaticClass() {
    static const il2cpp::Class klass = il2cpp::Class::Find("UnityEngine.Renderer");
    return klass;
}

bool Renderer::enabled() const {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "get_enabled", 0, {});
    return method ? method.Invoke<bool>(const_cast<Renderer*>(this)) : false;
}

bool Renderer::SetEnabled(bool value) {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "set_enabled", 1, {"System.Boolean"});
    if (!method) {
        return false;
    }
    method.Invoke<void>(const_cast<Renderer*>(this), value);
    return true;
}

Material* Renderer::material() const {
    static const il2cpp::Method method =
        ExactOrArity(StaticClass(), "get_material", 0, {});
    return method
               ? reinterpret_cast<Material*>(method.Invoke<Il2CppObject*>(const_cast<Renderer*>(this)))
               : nullptr;
}

Material* Renderer::sharedMaterial() const {
    static const il2cpp::Method method =
        ExactOrArity(StaticClass(), "get_sharedMaterial", 0, {});
    return method
               ? reinterpret_cast<Material*>(method.Invoke<Il2CppObject*>(const_cast<Renderer*>(this)))
               : nullptr;
}

il2cpp::ArrayView<Il2CppObject*> Renderer::materials() const {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "get_materials", 0, {});
    return method ? il2cpp::ArrayView<Il2CppObject*>(
                        method.Invoke<Il2CppArray<Il2CppObject*>*>(const_cast<Renderer*>(this)))
                  : il2cpp::ArrayView<Il2CppObject*>{};
}

Bounds Renderer::bounds() const {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "get_bounds", 0, {});
    return method ? method.Invoke<Bounds>(const_cast<Renderer*>(this)) : Bounds{};
}

bool Renderer::isVisible() const {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "get_isVisible", 0, {});
    return method ? method.Invoke<bool>(const_cast<Renderer*>(this)) : false;
}

int32_t Renderer::sortingOrder() const {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "get_sortingOrder", 0, {});
    return method ? method.Invoke<int32_t>(const_cast<Renderer*>(this)) : 0;
}

int32_t Renderer::shadowCastingMode() const {
    static const il2cpp::Method method =
        ExactOrArity(StaticClass(), "get_shadowCastingMode", 0, {});
    return method ? method.Invoke<int32_t>(const_cast<Renderer*>(this)) : 0;
}

bool Renderer::SetShadowCastingMode(int32_t mode) {
    static const il2cpp::Method method =
        ExactOrArity(StaticClass(), "set_shadowCastingMode", 1, {"UnityEngine.Rendering.ShadowCastingMode"});
    if (!method) {
        return false;
    }
    method.Invoke<void>(const_cast<Renderer*>(this), mode);
    return true;
}

il2cpp::Class Collider::StaticClass() {
    static const il2cpp::Class klass = il2cpp::Class::Find("UnityEngine.Collider");
    return klass;
}

bool Collider::enabled() const {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "get_enabled", 0, {});
    return method ? method.Invoke<bool>(const_cast<Collider*>(this)) : false;
}

bool Collider::SetEnabled(bool value) {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "set_enabled", 1, {"System.Boolean"});
    if (!method) {
        return false;
    }
    method.Invoke<void>(const_cast<Collider*>(this), value);
    return true;
}

bool Collider::isTrigger() const {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "get_isTrigger", 0, {});
    return method ? method.Invoke<bool>(const_cast<Collider*>(this)) : false;
}

bool Collider::SetIsTrigger(bool value) {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "set_isTrigger", 1, {"System.Boolean"});
    if (!method) {
        return false;
    }
    method.Invoke<void>(const_cast<Collider*>(this), value);
    return true;
}

Bounds Collider::bounds() const {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "get_bounds", 0, {});
    return method ? method.Invoke<Bounds>(const_cast<Collider*>(this)) : Bounds{};
}

Rigidbody* Collider::attachedRigidbody() const {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "get_attachedRigidbody", 0, {});
    return method
               ? reinterpret_cast<Rigidbody*>(method.Invoke<Il2CppObject*>(const_cast<Collider*>(this)))
               : nullptr;
}

float Collider::contactOffset() const {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "get_contactOffset", 0, {});
    return method ? method.Invoke<float>(const_cast<Collider*>(this)) : 0.0f;
}

Material* Collider::material() const {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "get_material", 0, {});
    return method
               ? reinterpret_cast<Material*>(method.Invoke<Il2CppObject*>(const_cast<Collider*>(this)))
               : nullptr;
}

bool Collider::SetMaterial(Material* value) {
    static const il2cpp::Method method =
        ExactOrArity(StaticClass(), "set_material", 1, {"UnityEngine.Material"});
    if (!method) {
        return false;
    }
    method.Invoke<void>(const_cast<Collider*>(this), value);
    return true;
}

Material* Collider::sharedMaterial() const {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "get_sharedMaterial", 0, {});
    return method
               ? reinterpret_cast<Material*>(method.Invoke<Il2CppObject*>(const_cast<Collider*>(this)))
               : nullptr;
}

il2cpp::Class Rigidbody::StaticClass() {
    static const il2cpp::Class klass = il2cpp::Class::Find("UnityEngine.Rigidbody");
    return klass;
}

#define PHA_RB_GET(TYPE, NAME)                                              \
    static const il2cpp::Method method =                                    \
        ExactOrArity(StaticClass(), "get_" NAME, 0, {});                    \
    return method ? method.Invoke<TYPE>(const_cast<Rigidbody*>(this)) : TYPE{};

#define PHA_RB_SET(TYPE, NAME, CONVERT)                                     \
    static const il2cpp::Method method =                                    \
        ExactOrArity(StaticClass(), "set_" NAME, 1, {CONVERT});             \
    if (!method) {                                                          \
        return false;                                                       \
    }                                                                       \
    method.Invoke<void>(const_cast<Rigidbody*>(this), value);               \
    return true;

Vector3 Rigidbody::velocity() const { PHA_RB_GET(Vector3, "velocity") }
bool Rigidbody::SetVelocity(const Vector3& value) { PHA_RB_SET(Vector3, "velocity", "UnityEngine.Vector3") }

Vector3 Rigidbody::angularVelocity() const { PHA_RB_GET(Vector3, "angularVelocity") }
bool Rigidbody::SetAngularVelocity(const Vector3& value) {
    PHA_RB_SET(Vector3, "angularVelocity", "UnityEngine.Vector3")
}

Vector3 Rigidbody::position() const { PHA_RB_GET(Vector3, "position") }
bool Rigidbody::SetPosition(const Vector3& value) { PHA_RB_SET(Vector3, "position", "UnityEngine.Vector3") }

Quaternion Rigidbody::rotation() const { PHA_RB_GET(Quaternion, "rotation") }
bool Rigidbody::SetRotation(const Quaternion& value) {
    PHA_RB_SET(Quaternion, "rotation", "UnityEngine.Quaternion")
}

float Rigidbody::mass() const { PHA_RB_GET(float, "mass") }
bool Rigidbody::SetMass(float value) { PHA_RB_SET(float, "mass", "System.Single") }

float Rigidbody::drag() const { PHA_RB_GET(float, "drag") }
bool Rigidbody::SetDrag(float value) { PHA_RB_SET(float, "drag", "System.Single") }

int32_t Rigidbody::interpolation() const { PHA_RB_GET(int32_t, "interpolation") }
bool Rigidbody::SetInterpolation(int32_t value) {
    PHA_RB_SET(int32_t, "interpolation", "UnityEngine.RigidbodyInterpolation")
}

int32_t Rigidbody::constraints() const { PHA_RB_GET(int32_t, "constraints") }

bool Rigidbody::useGravity() const { PHA_RB_GET(bool, "useGravity") }
bool Rigidbody::SetUseGravity(bool value) { PHA_RB_SET(bool, "useGravity", "System.Boolean") }

bool Rigidbody::isKinematic() const { PHA_RB_GET(bool, "isKinematic") }
bool Rigidbody::SetIsKinematic(bool value) { PHA_RB_SET(bool, "isKinematic", "System.Boolean") }

#undef PHA_RB_GET
#undef PHA_RB_SET

bool Rigidbody::AddForce(const Vector3& force) {
    static const il2cpp::Method method =
        ExactOrArity(StaticClass(), "AddForce", 1, {"UnityEngine.Vector3"});
    if (!method) {
        return false;
    }
    method.Invoke<void>(const_cast<Rigidbody*>(this), force);
    return true;
}

bool Rigidbody::MovePosition(const Vector3& position) {
    static const il2cpp::Method method =
        ExactOrArity(StaticClass(), "MovePosition", 1, {"UnityEngine.Vector3"});
    if (!method) {
        return false;
    }
    method.Invoke<void>(const_cast<Rigidbody*>(this), position);
    return true;
}

il2cpp::Class AudioBehaviour::StaticClass() {
    static const il2cpp::Class klass = il2cpp::Class::Find("UnityEngine.AudioBehaviour");
    return klass;
}

il2cpp::Class AudioSource::StaticClass() {
    static const il2cpp::Class klass = il2cpp::Class::Find("UnityEngine.AudioSource");
    return klass;
}

void AudioSource::Play() {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "Play", 0, {});
    if (method) {
        method.Invoke<void>(this);
    }
}

void AudioSource::Stop() {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "Stop", 0, {});
    if (method) {
        method.Invoke<void>(this);
    }
}

void AudioSource::Pause() {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "Pause", 0, {});
    if (method) {
        method.Invoke<void>(this);
    }
}

void AudioSource::UnPause() {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "UnPause", 0, {});
    if (method) {
        method.Invoke<void>(this);
    }
}

bool AudioSource::isPlaying() const {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "get_isPlaying", 0, {});
    return method ? method.Invoke<bool>(const_cast<AudioSource*>(this)) : false;
}

void AudioSource::PlayOneShot(AudioClip* clip) {
    static const il2cpp::Method method =
        ExactOrArity(StaticClass(), "PlayOneShot", 1, {"UnityEngine.AudioClip"});
    if (method) {
        method.Invoke<void>(this, clip);
    }
}

AudioClip* AudioSource::clip() const {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "get_clip", 0, {});
    return method
               ? reinterpret_cast<AudioClip*>(method.Invoke<Il2CppObject*>(const_cast<AudioSource*>(this)))
               : nullptr;
}

bool AudioSource::SetClip(AudioClip* value) {
    static const il2cpp::Method method =
        ExactOrArity(StaticClass(), "set_clip", 1, {"UnityEngine.AudioClip"});
    if (!method) {
        return false;
    }
    method.Invoke<void>(const_cast<AudioSource*>(this), value);
    return true;
}

#define PHA_AUDIO_GET(TYPE, NAME)                                           \
    static const il2cpp::Method method =                                    \
        ExactOrArity(StaticClass(), "get_" NAME, 0, {});                    \
    return method ? method.Invoke<TYPE>(const_cast<AudioSource*>(this)) : TYPE{};

#define PHA_AUDIO_SET(TYPE, NAME, CONVERT)                                  \
    static const il2cpp::Method method =                                    \
        ExactOrArity(StaticClass(), "set_" NAME, 1, {CONVERT});             \
    if (!method) {                                                          \
        return false;                                                       \
    }                                                                       \
    method.Invoke<void>(const_cast<AudioSource*>(this), value);             \
    return true;

float AudioSource::volume() const { PHA_AUDIO_GET(float, "volume") }
bool AudioSource::SetVolume(float value) { PHA_AUDIO_SET(float, "volume", "System.Single") }

float AudioSource::pitch() const { PHA_AUDIO_GET(float, "pitch") }
bool AudioSource::SetPitch(float value) { PHA_AUDIO_SET(float, "pitch", "System.Single") }

float AudioSource::time() const { PHA_AUDIO_GET(float, "time") }
bool AudioSource::SetTime(float value) { PHA_AUDIO_SET(float, "time", "System.Single") }

bool AudioSource::loop() const { PHA_AUDIO_GET(bool, "loop") }
bool AudioSource::SetLoop(bool value) { PHA_AUDIO_SET(bool, "loop", "System.Boolean") }

bool AudioSource::SetMute(bool value) { PHA_AUDIO_SET(bool, "mute", "System.Boolean") }

#undef PHA_AUDIO_GET
#undef PHA_AUDIO_SET

il2cpp::Class NavMeshAgent::StaticClass() {
    static const il2cpp::Class klass = il2cpp::Class::Find("UnityEngine.AI.NavMeshAgent");
    return klass;
}

Vector3 NavMeshAgent::destination() const {
    static const il2cpp::Method method =
        ExactOrArity(StaticClass(), "get_destination", 0, {});
    return method ? method.Invoke<Vector3>(const_cast<NavMeshAgent*>(this)) : Vector3{};
}

bool NavMeshAgent::SetDestination(const Vector3& value) {
    static const il2cpp::Method method =
        ExactOrArity(StaticClass(), "SetDestination", 1, {"UnityEngine.Vector3"});
    if (!method) {
        return false;
    }
    method.Invoke<void>(const_cast<NavMeshAgent*>(this), value);
    return true;
}

bool NavMeshAgent::SetDestinationInternal(const Vector3& value) {
    static const il2cpp::Method method =
        ExactOrArity(StaticClass(), "set_destination", 1, {"UnityEngine.Vector3"});
    if (!method) {
        return false;
    }
    method.Invoke<void>(const_cast<NavMeshAgent*>(this), value);
    return true;
}

Vector3 NavMeshAgent::velocity() const {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "get_velocity", 0, {});
    return method ? method.Invoke<Vector3>(const_cast<NavMeshAgent*>(this)) : Vector3{};
}

float NavMeshAgent::speed() const {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "get_speed", 0, {});
    return method ? method.Invoke<float>(const_cast<NavMeshAgent*>(this)) : 0.0f;
}

#define PHA_NAV_SET(TYPE, NAME, CONVERT)                                    \
    static const il2cpp::Method method =                                    \
        ExactOrArity(StaticClass(), "set_" NAME, 1, {CONVERT});             \
    if (!method) {                                                          \
        return false;                                                       \
    }                                                                       \
    method.Invoke<void>(const_cast<NavMeshAgent*>(this), value);            \
    return true;

bool NavMeshAgent::SetSpeed(float value) { PHA_NAV_SET(float, "speed", "System.Single") }
bool NavMeshAgent::SetRadius(float value) { PHA_NAV_SET(float, "radius", "System.Single") }
bool NavMeshAgent::SetHeight(float value) { PHA_NAV_SET(float, "height", "System.Single") }
bool NavMeshAgent::SetStopped(bool value) { PHA_NAV_SET(bool, "isStopped", "System.Boolean") }
bool NavMeshAgent::SetUpdatePosition(bool value) {
    PHA_NAV_SET(bool, "updatePosition", "System.Boolean")
}

#undef PHA_NAV_SET

float NavMeshAgent::remainingDistance() const {
    static const il2cpp::Method method =
        ExactOrArity(StaticClass(), "get_remainingDistance", 0, {});
    return method ? method.Invoke<float>(const_cast<NavMeshAgent*>(this)) : 0.0f;
}

bool NavMeshAgent::pathPending() const {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "get_pathPending", 0, {});
    return method ? method.Invoke<bool>(const_cast<NavMeshAgent*>(this)) : false;
}

bool NavMeshAgent::hasPath() const {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "get_hasPath", 0, {});
    return method ? method.Invoke<bool>(const_cast<NavMeshAgent*>(this)) : false;
}

bool NavMeshAgent::ResetPath() {
    static const il2cpp::Method method = ExactOrArity(StaticClass(), "ResetPath", 0, {});
    if (!method) {
        return false;
    }
    method.Invoke<void>(this);
    return true;
}

}  // namespace pha::unity
