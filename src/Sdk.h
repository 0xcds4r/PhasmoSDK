// SDK entry point.
#pragma once

#include <cstddef>
#include <string_view>

namespace pha {

class Sdk {
public:
    // Attaches to the running game: resolves GameAssembly.dll and every
    // il2cpp binding the SDK needs. Safe to call more than once.
    static bool Initialize(std::string_view game_module = "GameAssembly.dll");
    static bool IsReady();

    // Resolves the Unity classes the wrappers depend on and reports whether
    // the game build matches what the SDK was generated for.
    static bool Validate();

    // Names of the classes Validate() checks, useful for diagnostics.
    static const char* const* RequiredClasses(size_t* count);
};

}  // namespace pha
