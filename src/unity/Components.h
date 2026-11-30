// Unity component wrappers for the native-backed types.
//
// These classes have no managed fields, so the layout is just the UnityEngine
// object header plus their base chain; the behaviour lives in the engine and is
// reached through il2cpp method dispatch.
#pragma once

#include <string_view>

#include "il2cpp/Array.h"
#include "unity/Component.h"
#include "unity/Math.h"

namespace pha::unity {

class Material;
class Texture;
class AudioClip;
class Rigidbody;

class Renderer : public Component {
public:
    Renderer() = delete;

    static il2cpp::Class StaticClass();

    bool enabled() const;
    bool SetEnabled(bool value);

    Material* material() const;
    Material* sharedMaterial() const;
    il2cpp::ArrayView<Il2CppObject*> materials() const;
    Bounds bounds() const;

    bool isVisible() const;
    int32_t sortingOrder() const;
    int32_t shadowCastingMode() const;
    bool SetShadowCastingMode(int32_t mode);
};

class Collider : public Component {
public:
    Collider() = delete;

    static il2cpp::Class StaticClass();

    bool enabled() const;
    bool SetEnabled(bool value);

    bool isTrigger() const;
    bool SetIsTrigger(bool value);

    Bounds bounds() const;
    Rigidbody* attachedRigidbody() const;
    float contactOffset() const;

    Material* material() const;
    bool SetMaterial(Material* value);
    Material* sharedMaterial() const;
};

class Rigidbody : public Component {
public:
    Rigidbody() = delete;

    static il2cpp::Class StaticClass();

    Vector3 velocity() const;
    bool SetVelocity(const Vector3& value);
    Vector3 angularVelocity() const;
    bool SetAngularVelocity(const Vector3& value);

    Vector3 position() const;
    bool SetPosition(const Vector3& value);
    Quaternion rotation() const;
    bool SetRotation(const Quaternion& value);

    float mass() const;
    bool SetMass(float value);
    float drag() const;
    bool SetDrag(float value);
    int32_t interpolation() const;
    bool SetInterpolation(int32_t value);
    int32_t constraints() const;

    bool useGravity() const;
    bool SetUseGravity(bool value);
    bool isKinematic() const;
    bool SetIsKinematic(bool value);

    bool AddForce(const Vector3& force);
    bool MovePosition(const Vector3& position);
};

class AudioBehaviour : public Behaviour {
public:
    AudioBehaviour() = delete;

    static il2cpp::Class StaticClass();
};

class AudioSource : public AudioBehaviour {
public:
    AudioSource() = delete;

    static il2cpp::Class StaticClass();

    void Play();
    void Stop();
    void Pause();
    void UnPause();
    bool isPlaying() const;
    void PlayOneShot(AudioClip* clip);

    AudioClip* clip() const;
    bool SetClip(AudioClip* value);

    float volume() const;
    bool SetVolume(float value);
    float pitch() const;
    bool SetPitch(float value);
    float time() const;
    bool SetTime(float value);
    bool loop() const;
    bool SetLoop(bool value);
    bool SetMute(bool value);
};

class NavMeshAgent : public Behaviour {
public:
    NavMeshAgent() = delete;

    static il2cpp::Class StaticClass();

    Vector3 destination() const;
    bool SetDestination(const Vector3& value);
    bool SetDestinationInternal(const Vector3& value);

    Vector3 velocity() const;
    float speed() const;
    bool SetSpeed(float value);
    bool SetStopped(bool value);
    bool SetRadius(float value);
    bool SetHeight(float value);

    float remainingDistance() const;
    bool pathPending() const;
    bool hasPath() const;
    bool SetUpdatePosition(bool value);
    bool ResetPath();
};

static_assert(sizeof(Renderer) == 0x18, "Renderer layout");
static_assert(sizeof(Collider) == 0x18, "Collider layout");
static_assert(sizeof(Rigidbody) == 0x18, "Rigidbody layout");
static_assert(sizeof(AudioBehaviour) == 0x18, "AudioBehaviour layout");
static_assert(sizeof(AudioSource) == 0x18, "AudioSource layout");
static_assert(sizeof(NavMeshAgent) == 0x18, "NavMeshAgent layout");

}  // namespace pha::unity
