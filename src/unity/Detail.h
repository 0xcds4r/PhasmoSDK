// Shared helpers for the hand-written Unity wrappers.
#pragma once

#include <initializer_list>

#include "il2cpp/Class.h"

namespace pha::unity {

// Resolves an overload by parameter types and falls back to name+arity when
// the exact type names do not match this build (so a mismatch degrades to
// "method not found" instead of calling the wrong overload).
inline il2cpp::Method ExactOrArity(const il2cpp::Class& klass, const char* name, int argc,
                                   std::initializer_list<const char*> types) {
    if (klass && argc == static_cast<int>(types.size())) {
        if (il2cpp::Method exact = klass.GetMethodExact(name, types)) {
            return exact;
        }
    }
    return klass ? klass.GetMethod(name, argc) : il2cpp::Method{};
}

}  // namespace pha::unity
