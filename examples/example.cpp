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
