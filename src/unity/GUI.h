// UnityEngine.GUI: IMGUI helpers usable from an OnGUI hook.
#pragma once

#include <string_view>

#include "il2cpp/Class.h"
#include "il2cpp/String.h"
#include "unity/Math.h"

namespace pha::unity {

class GUI {
public:
    static il2cpp::Class StaticClass();

    // GUI.Label(Rect, string)
    static void Label(const Rect& position, std::string_view text);
    static void Label(const Rect& position, const il2cpp::String& text);
};

}  // namespace pha::unity
