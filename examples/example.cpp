// Compile-time smoke test for the generated SDK surface.
//
// The game only exists on Windows, so this file is not run anywhere: it exists
// to make sure every generated wrapper (layout, methods, properties, enums)
// actually compiles when instantiated.
#include <cstdio>

#include "Sdk.h"
#include "game/Game.h"
#include "unity/Components.h"
#include "unity/Physics.h"
#include "unity/Time.h"

using namespace pha;

namespace {

void PrintPlayer(const game::Player* player) {
    if (player == nullptr) {
        return;
    }
    std::printf("instance id: %d\n", player->GetInstanceID());
    std::printf("position: %.2f %.2f %.2f\n", player->GetTransform()->position().x,
                player->GetTransform()->position().y, player->GetTransform()->position().z);
    std::printf("alive: %d\n", static_cast<int>(!player->isDead));
    std::printf("speed: %.2f\n", player->movementSpeed);
}

}  // namespace

int main() {
    if (!Sdk::Initialize()) {
        return 1;
    }
    if (!Sdk::Validate()) {
        return 2;
    }

    // Version check: the generated layout is tied to the Unity runtime the game
    // was built with. The player bundle version is printed as well, but it is
    // not embedded in the analyzed binary, so by default only the engine
    // version is enforced (pass an expected game version to CheckVersion() to
    // pin that too).
    const Sdk::Version version = Sdk::GetVersion();
    std::printf("Phasmophobia %s | Unity %s | build %s\n", version.game.c_str(),
                version.unity.c_str(), version.build_guid.c_str());
    if (!Sdk::CheckVersion()) {
        std::printf("unsupported build: Unity %s, expected %s\n", version.unity.c_str(),
                    Sdk::ExpectedUnityVersion());
        return 3;
    }

    auto* player = unity::FindObjectOfType<game::Player>();
    PrintPlayer(player);

    // Physics queries with exact overload resolution.
    unity::RaycastHit hit{};
    if (unity::Physics::Raycast({0.0f, 1.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 10.0f, -1, &hit)) {
        std::printf("ground at %.2f\n", hit.point.y);
    }

    if (player != nullptr) {
        // Methods from the generated class itself.
        player->Awake();
        player->Update();

        // Inherited Unity API through the layout hierarchy.
        player->SetName("local-player");
        unity::Transform* transform = player->GetTransform();
        if (transform != nullptr) {
            transform->SetPosition(unity::Vector3{0.0f, 1.0f, 0.0f});
            transform->SetLocalEulerAngles(unity::Vector3{0.0f, 90.0f, 0.0f});
        }

        // Game-specific fields and enums.
        if (player->currentRoom != nullptr) {
            std::printf("room: %s\n", player->currentRoom->GetName().ToUtf8().c_str());
            // Managed string fields are Il2CppString*, same type as il2cpp::String.
            std::printf("room name: %s\n",
                        il2cpp::String(player->currentRoom->roomName).ToUtf8().c_str());
            std::printf("room type: %d\n", static_cast<int>(player->currentRoom->roomType));
        }
        if (player->ghostRaycastMask.m_Mask != 0) {
            std::printf("ghost mask: %d\n", player->ghostRaycastMask.m_Mask);
        }
    }

    // Native-backed Unity components reached through the hand-written wrappers.
    if (auto* renderer = player->GetComponent<unity::Renderer>()) {
        renderer->SetEnabled(true);
        const unity::Bounds bounds = renderer->bounds();
        std::printf("renderer bounds: %.2f\n", bounds.extents.x);
    }
    if (auto* body = player->GetComponent<unity::Rigidbody>()) {
        body->SetUseGravity(false);
        body->SetVelocity({0.0f, 0.0f, 0.0f});
    }
    if (auto* agent = player->GetComponent<unity::NavMeshAgent>()) {
        agent->SetSpeed(1.5f);
        agent->SetDestination({0.0f, 0.0f, 0.0f});
        std::printf("agent remaining: %.2f\n", agent->remainingDistance());
    }
    if (auto* source = player->GetComponent<unity::AudioSource>()) {
        source->SetVolume(0.5f);
        source->Play();
    }

    // Engine types with injected wrappers (layout still generated from the
    // type database, methods resolved through il2cpp metadata).
    if (auto* animator = player->GetComponent<game::UnityEngine_Animator>()) {
        animator->SetFloat(il2cpp::String::FromUtf8("Speed"), 1.0f);
        animator->SetBool(il2cpp::String::FromUtf8("Grounded"), true);
        animator->SetTrigger(il2cpp::String::FromUtf8("Jump"));
        animator->Play(il2cpp::String::FromUtf8("Idle"));
        const game::UnityEngine_AnimatorStateInfo state = animator->GetCurrentAnimatorStateInfo(0);
        (void)state;
    }
    if (auto* light = player->GetComponent<game::UnityEngine_Light>()) {
        light->set_intensity(2.0f);
        light->set_color({1.0f, 0.9f, 0.8f, 1.0f});
        light->set_range(12.0f);
    }
    if (auto* text = player->GetComponent<game::TMPro_TMP_Text>()) {
        text->set_text(il2cpp::String::FromUtf8("evidence"));
        text->set_fontSize(3.0f);
        (void)text->get_textBounds();
    }
    if (auto* line = player->GetComponent<game::UnityEngine_LineRenderer>()) {
        line->set_positionCount(2);
        line->SetPosition(0, {0.0f, 0.0f, 0.0f});
        line->SetPosition(1, {1.0f, 0.0f, 0.0f});
        line->set_startWidth(0.05f);
    }
    if (auto* particles = player->GetComponent<game::UnityEngine_ParticleSystem>()) {
        particles->Play();
        std::printf("particles: %d\n", particles->get_particleCount());
    }

    // Generated enum and static property wrappers.
    game::Achievement achievement = game::Achievement::ACH_REACH_PRESTIGE_ONE;
    std::printf("achievement: %d\n", static_cast<int>(achievement));
    std::printf("frame: %d\n", unity::Time::frameCount());
    std::printf("delta: %.4f\n", unity::Time::deltaTime());

    auto* ghost = static_cast<game::GhostAI*>(unity::Object::FindObjectOfType(game::GhostAI::StaticClass()));
    if (ghost != nullptr) {
        ghost->Init(nullptr);
        std::printf("ghost state: %d\n", static_cast<int>(ghost->currentState));
    }
    return 0;
}
