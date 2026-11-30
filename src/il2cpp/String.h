// Managed System.String handle with UTF-8/UTF-16 conversion.
#pragma once

#include <string>
#include <string_view>

#include "il2cpp/Types.h"

namespace pha::il2cpp {

class String {
public:
    String() = default;
    explicit String(Il2CppString* string) : m_string(string) {}

    static String FromUtf8(std::string_view text);
    static String FromUtf16(const char16_t* chars, int32_t length);

    Il2CppString* raw() const { return m_string; }
    explicit operator bool() const { return m_string != nullptr; }
    operator Il2CppString*() const { return m_string; }

    int32_t Length() const;
    const char16_t* Chars() const;

    std::u16string ToUtf16() const;
    std::string ToUtf8() const;

    bool empty() const { return Length() == 0; }
    bool operator==(const String& other) const;
    bool operator!=(const String& other) const { return !(*this == other); }
    std::string str() const { return ToUtf8(); }

private:
    Il2CppString* m_string = nullptr;
};

}  // namespace pha::il2cpp
