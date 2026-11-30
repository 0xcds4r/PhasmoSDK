#include "unity/Application.h"

#include <string_view>

#include "unity/Types.h"

namespace pha::unity {
namespace {

il2cpp::String GetString(const char* property) {
    static const il2cpp::Method version = Application::StaticClass().GetMethod("get_version", 0);
    static const il2cpp::Method unity_version =
        Application::StaticClass().GetMethod("get_unityVersion", 0);
    static const il2cpp::Method build_guid =
        Application::StaticClass().GetMethod("get_buildGUID", 0);
    static const il2cpp::Method product_name =
        Application::StaticClass().GetMethod("get_productName", 0);
    static const il2cpp::Method company_name =
        Application::StaticClass().GetMethod("get_companyName", 0);
    static const il2cpp::Method data_path =
        Application::StaticClass().GetMethod("get_persistentDataPath", 0);

    const il2cpp::Method* method = nullptr;
    const std::string_view name(property);
    if (name == "version") {
        method = &version;
    } else if (name == "unityVersion") {
        method = &unity_version;
    } else if (name == "buildGUID") {
        method = &build_guid;
    } else if (name == "productName") {
        method = &product_name;
    } else if (name == "companyName") {
        method = &company_name;
    } else if (name == "persistentDataPath") {
        method = &data_path;
    }
    if (method == nullptr || !*method) {
        return {};
    }
    return il2cpp::String(method->InvokeStatic<Il2CppString*>());
}

}  // namespace

il2cpp::Class Application::StaticClass() {
    static const il2cpp::Class klass = il2cpp::Class::Find("UnityEngine.Application");
    return klass;
}

il2cpp::String Application::version() { return GetString("version"); }
il2cpp::String Application::unityVersion() { return GetString("unityVersion"); }
il2cpp::String Application::buildGUID() { return GetString("buildGUID"); }
il2cpp::String Application::productName() { return GetString("productName"); }
il2cpp::String Application::companyName() { return GetString("companyName"); }
il2cpp::String Application::persistentDataPath() { return GetString("persistentDataPath"); }

int32_t Application::platform() {
    static const il2cpp::Method method = StaticClass().GetMethod("get_platform", 0);
    return method ? method.InvokeStatic<int32_t>() : 0;
}

bool Application::isPlaying() {
    static const il2cpp::Method method = StaticClass().GetMethod("get_isPlaying", 0);
    return method ? method.InvokeStatic<bool>() : false;
}

}  // namespace pha::unity
