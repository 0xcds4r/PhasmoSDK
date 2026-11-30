// SDK entry point.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace pha {

class Sdk {
public:
    // What the running game reports for itself.
    struct Version {
        std::string game;        // Application.version, e.g. "0.16.2.1"
        std::string unity;       // Application.unityVersion, e.g. "2022.3.40f1"
        std::string build_guid;  // Application.buildGUID
    };

    // Attaches to the running game: resolves GameAssembly.dll and every
    // il2cpp binding the SDK needs. Safe to call more than once.
    static bool Initialize(std::string_view game_module = "GameAssembly.dll");
    static bool IsReady();

    // Resolves the Unity classes the wrappers depend on and reports whether
    // the game build matches what the SDK was generated for.
    static bool Validate();

    // Reads Application.version / unityVersion / buildGUID from the game.
    // Empty fields when the SDK is not initialized.
    static Version GetVersion();

    // Unity engine version the SDK was generated against, recovered from the
    // analyzed GameAssembly.dll.
    static const char* ExpectedUnityVersion();

    // True when the Unity engine version matches. When `expected_game_version`
    // is non-empty the player version must match it as well, e.g.
    // CheckVersion("0.16.2.1").
    static bool CheckVersion(std::string_view expected_game_version = {});

    // Names of the classes Validate() checks, useful for diagnostics.
    static const char* const* RequiredClasses(size_t* count);
};

}  // namespace pha
