#include "il2cpp/Method.h"

#include <cstring>

#include "il2cpp/Class.h"

namespace pha::il2cpp {

Method Method::Find(const Class& klass, const char* name, int argc) {
    return klass.GetMethod(name, argc);
}

}  // namespace pha::il2cpp
