// Behavioural naming aid for obfuscated fields.
//
// Names in this build are gone; what remains is the layout. For a live object
// the only signal that tells `field_2a` from `field_2b` is what they do, so
// this watcher prints a line every time a primitive field changes:
//
//   watch: Player+0x2a bool false -> true
//
// Turn a field on in-game, look at the log, and the name is usually obvious.
#pragma once

#include <functional>
#include <string>

#include "il2cpp/Types.h"

namespace pha::diagnostics {

// Compares the primitive fields of `object` with the previous call and reports
// every change through `sink`. Non-primitive fields (references, structs) are
// skipped: they cannot be classified from a raw read.
void WatchFields(const char* label, const il2cpp::Il2CppClass* klass, const void* object,
                 const std::function<void(const std::string&)>& sink);

// Forgets everything, e.g. when the watched object is replaced.
void ResetWatch();

}  // namespace pha::diagnostics
