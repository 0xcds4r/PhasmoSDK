#include "unity/GUI.h"

namespace pha::unity {

il2cpp::Class GUI::StaticClass() {
    static const il2cpp::Class klass = il2cpp::Class::Find("UnityEngine.GUI");
    return klass;
}

void GUI::Label(const Rect& position, std::string_view text) {
    Label(position, il2cpp::String::FromUtf8(text));
}

void GUI::Label(const Rect& position, const il2cpp::String& text) {
    static const il2cpp::Method method = StaticClass().GetMethod("Label", 2);
    if (!method || !text) {
        return;
    }
    method.InvokeStatic<void>(position, text.raw());
}

}  // namespace pha::unity
