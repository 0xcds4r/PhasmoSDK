// UnityEngine.Application: build and runtime identification.
#pragma once

#include <cstdint>

#include "il2cpp/Class.h"
#include "il2cpp/String.h"

namespace pha::unity {

class Application {
public:
    static il2cpp::Class StaticClass();

    // Player bundle version, e.g. "0.16.2.1" (from the game's data files, so
    // it is only known at runtime).
    static il2cpp::String version();

    // Unity engine version, e.g. "2022.3.40f1".
    static il2cpp::String unityVersion();

    // 32-hex identifier of the player build.
    static il2cpp::String buildGUID();

    static il2cpp::String productName();
    static il2cpp::String companyName();
    static il2cpp::String persistentDataPath();

    static int32_t platform();
    static bool isPlaying();
};

}  // namespace pha::unity
