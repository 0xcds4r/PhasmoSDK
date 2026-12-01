#include "il2cpp/Method.h"

#include <cstring>

#include "il2cpp/Api.h"
#include "il2cpp/Class.h"

namespace pha::il2cpp {

Method Method::Find(const Class& klass, const char* name, int argc) {
    return klass.GetMethod(name, argc);
}

Il2CppObject* Method::InvokeRaw(void* instance, void** params,
                                Il2CppObject** exception) const {
    const auto& api = api::Get();
    if (m_info == nullptr || api.runtime_invoke == nullptr) {
        return nullptr;
    }
    if (exception != nullptr) {
        *exception = nullptr;
    }
    return api.runtime_invoke(m_info, instance, params, exception);
}

}  // namespace pha::il2cpp
