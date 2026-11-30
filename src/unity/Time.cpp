#include "unity/Time.h"

namespace pha::unity {
il2cpp::Class Time::StaticClass() {
    static const il2cpp::Class klass = il2cpp::Class::Find("UnityEngine.Time");
    return klass;
}

// Each getter keeps its own cached MethodInfo: a shared template static
// would collapse every property onto whichever method was resolved first.
#define PHA_TIME_GETTER(RETURN, METHOD)             \
    static const il2cpp::Method method =            \
        Time::StaticClass().GetMethod(METHOD, 0);   \
    return method ? method.InvokeStatic<RETURN>() : RETURN{};

float Time::deltaTime() { PHA_TIME_GETTER(float, "get_deltaTime") }
float Time::fixedDeltaTime() { PHA_TIME_GETTER(float, "get_fixedDeltaTime") }
float Time::unscaledDeltaTime() { PHA_TIME_GETTER(float, "get_unscaledDeltaTime") }
float Time::time() { PHA_TIME_GETTER(float, "get_time") }
float Time::unscaledTime() { PHA_TIME_GETTER(float, "get_unscaledTime") }
float Time::fixedUnscaledTime() { PHA_TIME_GETTER(float, "get_fixedUnscaledTime") }
float Time::timeSinceLevelLoad() { PHA_TIME_GETTER(float, "get_timeSinceLevelLoad") }
float Time::smoothDeltaTime() { PHA_TIME_GETTER(float, "get_smoothDeltaTime") }
float Time::realtimeSinceStartup() { PHA_TIME_GETTER(float, "get_realtimeSinceStartup") }
double Time::realtimeSinceStartupAsDouble() {
    PHA_TIME_GETTER(double, "get_realtimeSinceStartupAsDouble")
}
double Time::unscaledTimeAsDouble() { PHA_TIME_GETTER(double, "get_unscaledTimeAsDouble") }
int32_t Time::frameCount() { PHA_TIME_GETTER(int32_t, "get_frameCount") }
int32_t Time::renderedFrameCount() { PHA_TIME_GETTER(int32_t, "get_renderedFrameCount") }
float Time::timeScale() { PHA_TIME_GETTER(float, "get_timeScale") }

#undef PHA_TIME_GETTER

bool Time::SetFixedDeltaTime(float value) {
    static const il2cpp::Method method = StaticClass().GetMethod("set_fixedDeltaTime", 1);
    if (!method) {
        return false;
    }
    method.InvokeStatic<void>(value);
    return true;
}

bool Time::SetTimeScale(float value) {
    static const il2cpp::Method method = StaticClass().GetMethod("set_timeScale", 1);
    if (!method) {
        return false;
    }
    method.InvokeStatic<void>(value);
    return true;
}

}  // namespace pha::unity
