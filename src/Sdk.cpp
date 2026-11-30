#include "Sdk.h"

#include <array>
#include <cstddef>
#include <utility>

#include <string>

#include "il2cpp/Api.h"
#include "il2cpp/Class.h"
#include "unity/Application.h"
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
    // Names of fields the generated layout relies on. A build that obfuscates
    // member names (or renames things) keeps the classes but not the fields, so
    // this catches a layout that would otherwise be silently misread.
    static constexpr std::array<std::pair<const char*, const char*>, 4> kRequiredFields = {{
        {"Player", "isDead"},
        {"Player", "movementSpeed"},
        {"GhostAI", "currentState"},
        {"LevelRoom", "roomName"},
    }};
    for (const auto& [class_name, field_name] : kRequiredFields) {
        il2cpp::Class klass = il2cpp::Class::Find(class_name);
        if (!klass || klass.GetField(field_name) == nullptr) {
            return false;
        }
    }
    return true;
}

Sdk::Version Sdk::GetVersion() {
    Version version;
    if (!IsReady()) {
        return version;
    }
    version.game = unity::Application::version().ToUtf8();
    version.unity = unity::Application::unityVersion().ToUtf8();
    version.build_guid = unity::Application::buildGUID().ToUtf8();
    return version;
}

const char* Sdk::ExpectedUnityVersion() {
    // Recovered from the analyzed GameAssembly.dll (the only "20xx.y.z(...)"
    // string embedded in the binary). A different value means the game ships a
    // different Unity runtime, so the managed layout may have moved.
    return "2022.3.40f1";
}

bool Sdk::CheckVersion(std::string_view expected_game_version) {
    if (!IsReady()) {
        return false;
    }
    const Version version = GetVersion();
    if (version.unity != ExpectedUnityVersion()) {
        return false;
    }
    if (!expected_game_version.empty() && version.game != expected_game_version) {
        return false;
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
