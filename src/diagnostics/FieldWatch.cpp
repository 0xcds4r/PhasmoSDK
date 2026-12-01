#include "diagnostics/FieldWatch.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unordered_map>

#include "il2cpp/Api.h"

namespace pha::diagnostics {
namespace {

using namespace il2cpp;  // enum constants and the C API live there
namespace api = il2cpp::api;

struct Value {
    uint64_t bits = 0;
    uint8_t kind = 0;
};

std::unordered_map<uint64_t, Value> g_previous;

size_t SizeOf(Il2CppTypeEnum kind) {
    switch (kind) {
        case IL2CPP_TYPE_BOOLEAN:
        case IL2CPP_TYPE_I1:
        case IL2CPP_TYPE_U1:
            return 1;
        case IL2CPP_TYPE_CHAR:
        case IL2CPP_TYPE_I2:
        case IL2CPP_TYPE_U2:
            return 2;
        case IL2CPP_TYPE_I4:
        case IL2CPP_TYPE_U4:
        case IL2CPP_TYPE_R4:
            return 4;
        case IL2CPP_TYPE_I8:
        case IL2CPP_TYPE_U8:
        case IL2CPP_TYPE_R8:
            return 8;
        default:
            return 0;
    }
}

std::string Describe(Il2CppTypeEnum kind, uint64_t bits) {
    char buffer[96] = {};
    const uint32_t low = static_cast<uint32_t>(bits);
    switch (kind) {
        case IL2CPP_TYPE_BOOLEAN:
            return bits != 0 ? "true" : "false";
        case IL2CPP_TYPE_I1:
            std::snprintf(buffer, sizeof(buffer), "%d", static_cast<int8_t>(low));
            break;
        case IL2CPP_TYPE_U1:
            std::snprintf(buffer, sizeof(buffer), "%u", static_cast<uint8_t>(low));
            break;
        case IL2CPP_TYPE_I2:
            std::snprintf(buffer, sizeof(buffer), "%d", static_cast<int16_t>(low));
            break;
        case IL2CPP_TYPE_U2:
        case IL2CPP_TYPE_CHAR:
            std::snprintf(buffer, sizeof(buffer), "%u", static_cast<uint16_t>(low));
            break;
        case IL2CPP_TYPE_I4:
            std::snprintf(buffer, sizeof(buffer), "%d", static_cast<int32_t>(low));
            break;
        case IL2CPP_TYPE_U4:
            std::snprintf(buffer, sizeof(buffer), "%u", low);
            break;
        case IL2CPP_TYPE_I8:
            std::snprintf(buffer, sizeof(buffer), "%lld", static_cast<long long>(bits));
            break;
        case IL2CPP_TYPE_U8:
            std::snprintf(buffer, sizeof(buffer), "%llu", static_cast<unsigned long long>(bits));
            break;
        case IL2CPP_TYPE_R4: {
            float value = 0.0f;
            std::memcpy(&value, &low, sizeof(value));
            std::snprintf(buffer, sizeof(buffer), "%.3f", static_cast<double>(value));
            break;
        }
        case IL2CPP_TYPE_R8: {
            double value = 0.0;
            std::memcpy(&value, &bits, sizeof(value));
            std::snprintf(buffer, sizeof(buffer), "%.3f", value);
            break;
        }
        default:
            return {};
    }
    return buffer;
}

const char* KindName(Il2CppTypeEnum kind) {
    switch (kind) {
        case IL2CPP_TYPE_BOOLEAN: return "bool";
        case IL2CPP_TYPE_I1: return "sbyte";
        case IL2CPP_TYPE_U1: return "byte";
        case IL2CPP_TYPE_I2: return "short";
        case IL2CPP_TYPE_U2: return "ushort";
        case IL2CPP_TYPE_CHAR: return "char";
        case IL2CPP_TYPE_I4: return "int";
        case IL2CPP_TYPE_U4: return "uint";
        case IL2CPP_TYPE_I8: return "long";
        case IL2CPP_TYPE_U8: return "ulong";
        case IL2CPP_TYPE_R4: return "float";
        case IL2CPP_TYPE_R8: return "double";
        default: return "?";
    }
}

}  // namespace

void WatchFields(const char* label, const il2cpp::Il2CppClass* klass, const void* object,
                 const std::function<void(const std::string&)>& sink) {
    const auto& bindings = api::Get();
    if (klass == nullptr || object == nullptr || bindings.class_get_fields == nullptr || !sink) {
        return;
    }

    const auto* bytes = static_cast<const uint8_t*>(object);
    void* iterator = nullptr;
    while (FieldInfo* field =
               bindings.class_get_fields(const_cast<Il2CppClass*>(klass), &iterator)) {
        if (field->type == nullptr || (field->type->attrs() & 0x0010) != 0) {
            continue;  // static fields are not part of the instance
        }
        const auto kind = field->type->type();
        const size_t size = SizeOf(kind);
        if (size == 0) {
            continue;
        }

        const int32_t offset = field->offset;
        if (offset <= 0) {
            continue;
        }
        uint64_t bits = 0;
        std::memcpy(&bits, bytes + offset, size);

        const uint64_t key = (static_cast<uint64_t>(reinterpret_cast<uintptr_t>(klass)) << 16) ^
                             (static_cast<uint64_t>(offset) & 0xFFFF);
        auto found = g_previous.find(key);
        if (found == g_previous.end()) {
            g_previous.emplace(key, Value{bits, static_cast<uint8_t>(kind)});
            continue;
        }
        if (found->second.bits == bits) {
            continue;
        }

        char header[64] = {};
        std::snprintf(header, sizeof(header), "watch: %s+0x%02x %s", label, offset,
                      KindName(kind));
        const std::string before = Describe(kind, found->second.bits);
        const std::string after = Describe(kind, bits);
        found->second.bits = bits;
        sink(std::string(header) + " " + before + " -> " + after);
    }
}

void ResetWatch() { g_previous.clear(); }

}  // namespace pha::diagnostics
