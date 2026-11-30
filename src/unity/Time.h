// UnityEngine.Time (static clock/properties).
#pragma once

#include <cstdint>

#include "il2cpp/Class.h"

namespace pha::unity {

class Time {
public:
    static il2cpp::Class StaticClass();

    static float deltaTime();
    static float fixedDeltaTime();
    static bool SetFixedDeltaTime(float value);
    static float unscaledDeltaTime();
    static float time();
    static float unscaledTime();
    static float fixedUnscaledTime();
    static float timeSinceLevelLoad();
    static float smoothDeltaTime();
    static float realtimeSinceStartup();
    static double realtimeSinceStartupAsDouble();
    static double unscaledTimeAsDouble();
    static int32_t frameCount();
    static int32_t renderedFrameCount();
    static float timeScale();
    static bool SetTimeScale(float value);
};

}  // namespace pha::unity
