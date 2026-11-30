#include "Sdk.h"

#include <array>
#include <cstddef>

#include "il2cpp/Api.h"
#include "il2cpp/Class.h"
#include "unity/Camera.h"
#include "unity/GameObject.h"
#include "unity/Object.h"
#include "unity/Time.h"
#include "unity/Transform.h"

namespace pha {
namespace {

// Every Unity class the wrappers rely on. If one of these fails to resolve the
// SDK is running against an unexpected game build.
constexpr std::array<const char*, 12> kRequiredClasses = {
    // Unity runtime types every wrapper depends on.
    "UnityEngine.Object",
    "UnityEngine.Component",
    "UnityEngine.Behaviour",
    "UnityEngine.MonoBehaviour",
    "UnityEngine.GameObject",
    "UnityEngine.Transform",
    "UnityEngine.Time",
    "UnityEngine.Camera",
    // Game types: these also prove the generated layout matches this build.
    "Player",
    "GhostAI",
    "GhostInfo",
    "LevelRoom",
};

}  // namespace

bool Sdk::Initialize(std::string_view game_module) {
    if (il2cpp::api::IsReady()) {
        return true;
    }
    if (!il2cpp::api::Init(game_module)) {
        return false;
    }
    if (il2cpp::api::AssemblyImageOffset() < 0) {
        // Without a confirmed Il2CppAssembly -> Il2CppImage offset no managed
        // class can be resolved, so treat this as a hard failure instead of
        // crashing later inside il2cpp.
        return false;
    }
    return true;
}

bool Sdk::IsReady() { return il2cpp::api::IsReady() && il2cpp::api::AssemblyImageOffset() >= 0; }

bool Sdk::Validate() {
    if (!IsReady()) {
        return false;
    }
    for (const char* name : kRequiredClasses) {
        if (!il2cpp::Class::Find(name)) {
            return false;
        }
    }
    return true;
}

const char* const* Sdk::RequiredClasses(size_t* count) {
    if (count != nullptr) {
        *count = kRequiredClasses.size();
    }
    return kRequiredClasses.data();
}

}  // namespace pha
