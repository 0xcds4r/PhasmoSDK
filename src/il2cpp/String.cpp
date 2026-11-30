#include "il2cpp/String.h"

#include <cstring>

#include "il2cpp/Api.h"

namespace pha::il2cpp {

String String::FromUtf8(std::string_view text) {
    const auto& api = api::Get();
    if (api.string_new == nullptr) {
        return {};
    }
    // il2cpp_string_new expects a null-terminated buffer.
    std::string buffer(text);
    return String(api.string_new(buffer.c_str()));
}

String String::FromUtf16(const char16_t* chars, int32_t length) {
    const auto& api = api::Get();
    if (api.string_new_utf16 == nullptr || chars == nullptr || length < 0) {
        return {};
    }
    return String(api.string_new_utf16(chars, length));
}

int32_t String::Length() const {
    if (m_string == nullptr) {
        return 0;
    }
    const auto& api = api::Get();
    if (api.string_length != nullptr) {
        return api.string_length(m_string);
    }
    return m_string->length;
}

const char16_t* String::Chars() const {
    if (m_string == nullptr) {
        return nullptr;
    }
    const auto& api = api::Get();
    if (api.string_chars != nullptr) {
        return api.string_chars(m_string);
    }
    return m_string->chars;
}

std::u16string String::ToUtf16() const {
    const char16_t* chars = Chars();
    const int32_t length = Length();
    if (chars == nullptr || length <= 0) {
        return {};
    }
    return std::u16string(chars, static_cast<size_t>(length));
}

namespace {

// Minimal UTF-16 -> UTF-8 encoder. Handles surrogate pairs and replaces lone
// surrogates, which is enough for reading game strings without pulling in ICU.
void AppendUtf8(std::string& out, uint32_t codepoint) {
    if (codepoint <= 0x7F) {
        out.push_back(static_cast<char>(codepoint));
    } else if (codepoint <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (codepoint >> 6)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else if (codepoint <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (codepoint >> 12)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (codepoint >> 18)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    }
}

}  // namespace

std::string String::ToUtf8() const {
    const char16_t* chars = Chars();
    const int32_t length = Length();
    if (chars == nullptr || length <= 0) {
        return {};
    }

    std::string out;
    out.reserve(static_cast<size_t>(length));
    for (int32_t i = 0; i < length; ++i) {
        uint32_t unit = chars[i];
        if (unit >= 0xD800 && unit <= 0xDBFF && i + 1 < length) {
            const uint32_t low = chars[i + 1];
            if (low >= 0xDC00 && low <= 0xDFFF) {
                unit = 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00);
                ++i;
            } else {
                unit = 0xFFFD;
            }
        } else if (unit >= 0xDC00 && unit <= 0xDFFF) {
            unit = 0xFFFD;
        }
        AppendUtf8(out, unit);
    }
    return out;
}

bool String::operator==(const String& other) const {
    if (m_string == other.m_string) {
        return true;
    }
    if (m_string == nullptr || other.m_string == nullptr) {
        return false;
    }
    const int32_t length = Length();
    if (length != other.Length()) {
        return false;
    }
    const char16_t* lhs = Chars();
    const char16_t* rhs = other.Chars();
    if (lhs == nullptr || rhs == nullptr) {
        return false;
    }
    return std::memcmp(lhs, rhs, static_cast<size_t>(length) * sizeof(char16_t)) == 0;
}

}  // namespace pha::il2cpp
