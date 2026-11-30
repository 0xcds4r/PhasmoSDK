// Compile-time smoke test for the generated SDK surface.
//
// The game only exists on Windows, so this file is not run anywhere: it exists
// to make sure the generated wrappers (layout, methods, enums) actually compile
// when instantiated, and to show the intended usage.
#include <cstdio>

#include "Sdk.h"
#include "game/Game.h"
#include "unity/Components.h"
#include "unity/Physics.h"
#include "unity/Time.h"

using namespace pha;

namespace {

void PrintPlayer(game::Player* player) {
    if (player == nullptr) {
        return;
    }
    std::printf("player: %s\n", player->GetName().ToUtf8().c_str());
    unity::Transform* transform = player->GetTransform();
    if (transform != nullptr) {
        const unity::Vector3 position = transform->position();
        std::printf("position: %.2f %.2f %.2f\n", position.x, position.y, position.z);
    }
    if (player->currentRoom != nullptr) {
        std::printf("room lights on: %d\n",
                    static_cast<int>(player->currentRoom->AreRoomLightsOn(true)));
    }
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
    // was built with. The player version is printed too, but it is not embedded
    // in the analyzed binary, so by default only the engine version is enforced
    // (pass an expected game version to CheckVersion() to pin that as well).
    const Sdk::Version version = Sdk::GetVersion();
    std::printf("Phasmophobia %s | Unity %s | build %s\n", version.game.c_str(),
                version.unity.c_str(), version.build_guid.c_str());
    if (!Sdk::CheckVersion()) {
        std::printf("unsupported build: Unity %s, expected %s\n", version.unity.c_str(),
                    Sdk::ExpectedUnityVersion());
        return 3;
    }

    PrintPlayer(unity::FindObjectOfType<game::Player>());

    auto* player = unity::FindObjectOfType<game::Player>();
    if (player != nullptr) {
        player->Awake();
        player->Update();
        player->SetName("local-player");
        if (auto* renderer = player->GetComponent<unity::Renderer>()) {
            renderer->SetEnabled(true);
            std::printf("renderer bounds: %.2f\n", renderer->bounds().extents.x);
        }
        if (auto* body = player->GetComponent<unity::Rigidbody>()) {
            body->SetUseGravity(false);
            body->SetVelocity({0.0f, 0.0f, 0.0f});
        }
        if (auto* audio = player->GetComponent<unity::AudioSource>()) {
            audio->SetVolume(0.5f);
        }
    }

    // Physics queries with exact overload resolution.
    unity::RaycastHit hit{};
    if (unity::Physics::Raycast({0.0f, 1.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 10.0f, -1, &hit)) {
        std::printf("ground at %.2f\n", hit.point.y);
    }

    std::printf("frame: %d, delta: %.4f\n", unity::Time::frameCount(), unity::Time::deltaTime());

    auto* ghost = unity::FindObjectOfType<game::GhostAI>();
    if (ghost != nullptr) {
        ghost->ForceFlash(false);
    }

    auto* room = unity::FindObjectOfType<game::LevelRoom>();
    if (room != nullptr) {
        room->Update();
    }
    return 0;
}
