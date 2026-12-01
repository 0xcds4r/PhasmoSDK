#include "il2cpp/Class.h"

#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

namespace pha::il2cpp {
namespace {

std::unordered_map<std::string, Il2CppClass*> g_class_cache;
std::mutex g_cache_mutex;

bool Matches(Il2CppClass* klass, std::string_view ns, std::string_view name) {
    if (klass == nullptr) {
        return false;
    }
    const char* klass_name = klass->_1.name;
    const char* klass_ns = klass->_1.namespaze;
    if (klass_name == nullptr) {
        return false;
    }
    if (name.compare(klass_name) != 0) {
        return false;
    }
    if (ns.empty()) {
        return klass_ns == nullptr || klass_ns[0] == '\0';
    }
    return klass_ns != nullptr && ns.compare(klass_ns) == 0;
}

}  // namespace

Class Class::Find(std::string_view full_name) {
    if (full_name.empty()) {
        return {};
    }

    {
        std::lock_guard lock(g_cache_mutex);
        auto it = g_class_cache.find(std::string(full_name));
        if (it != g_class_cache.end()) {
            return Class(it->second);
        }
    }

    std::string_view ns;
    std::string_view name = full_name;
    if (auto dot = full_name.rfind('.'); dot != std::string_view::npos) {
        ns = full_name.substr(0, dot);
        name = full_name.substr(dot + 1);
    }

    Class result = Find(ns, name);
    if (!result) {
        // Cache misses too: a missing class is usually a wrong version and
        // we do not want to walk every assembly on each call.
        std::lock_guard lock(g_cache_mutex);
        g_class_cache.emplace(std::string(full_name), nullptr);
    }
    return result;
}

Class Class::Find(std::string_view ns, std::string_view name) {
    const auto& api = api::Get();
    if (!api::IsReady() || api.domain_get_assemblies == nullptr) {
        return {};
    }

    const std::string ns_str(ns);
    const std::string name_str(name);

    size_t count = 0;
    Il2CppAssembly** assemblies = api.domain_get_assemblies(nullptr, &count);
    if (assemblies == nullptr) {
        return {};
    }

    for (size_t i = 0; i < count; ++i) {
        Il2CppImage* image = api::AssemblyImage(assemblies[i]);
        if (image == nullptr) {
            continue;
        }
        Il2CppClass* klass = api.class_from_name(image, ns_str.c_str(), name_str.c_str());
        if (Matches(klass, ns, name)) {
            std::lock_guard lock(g_cache_mutex);
            g_class_cache.emplace(ns_str + (ns_str.empty() ? "" : ".") + name_str, klass);
            return Class(klass);
        }
    }
    return {};
}

Class Class::Of(const Il2CppObject* object) {
    return Class(object != nullptr ? object->klass : nullptr);
}

std::string Class::FullName() const {
    if (m_klass == nullptr) {
        return {};
    }
    const char* ns = m_klass->_1.namespaze;
    const char* name = m_klass->_1.name;
    std::string result;
    if (ns != nullptr && ns[0] != '\0') {
        result += ns;
        result += '.';
    }
    if (name != nullptr) {
        result += name;
    }
    return result;
}

bool Class::IsSubclassOf(const Class& base) const {
    if (m_klass == nullptr || base.m_klass == nullptr) {
        return false;
    }
    for (Il2CppClass* current = m_klass; current != nullptr; current = current->_1.parent) {
        if (current == base.m_klass) {
            return true;
        }
    }
    return false;
}

bool Class::IsValueType() const {
    return m_klass != nullptr && m_klass->_1.byval_arg.type() == IL2CPP_TYPE_VALUETYPE;
}

bool Class::IsEnum() const {
    if (!IsValueType()) {
        return false;
    }
    Class parent = Parent();
    const char* name = parent.Name();
    const char* ns = parent.Namespace();
    return name != nullptr && std::strcmp(name, "Enum") == 0 && ns != nullptr &&
           std::strcmp(ns, "System") == 0;
}

size_t Class::MethodCount() const {
    return m_klass != nullptr ? m_klass->_2.method_count : 0;
}

Method Class::MethodAt(size_t index) const {
    if (m_klass == nullptr || index >= m_klass->_2.method_count || m_klass->_1.methods == nullptr) {
        return {};
    }
    return Method(m_klass->_1.methods[index]);
}

Method Class::GetMethod(const char* name, int argc) const {
    if (m_klass == nullptr || name == nullptr) {
        return {};
    }
    // The runtime's own lookup is authoritative and skips entries that are
    // not plain MethodInfo pointers (generated/injected methods live in a
    // separate table in recent metadata versions, and walking the raw array
    // across them dereferences code addresses).
    const auto& api = api::Get();
    if (api.class_get_method_from_name != nullptr && argc >= 0) {
        if (MethodInfo* info = api.class_get_method_from_name(m_klass, name, argc)) {
            return Method(info);
        }
        return {};
    }
    if (m_klass->_1.methods == nullptr) {
        return {};
    }
    for (uint16_t i = 0; i < m_klass->_2.method_count; ++i) {
        const MethodInfo* info = m_klass->_1.methods[i];
        if (info == nullptr || info->name == nullptr) {
            continue;
        }
        if (std::strcmp(info->name, name) != 0) {
            continue;
        }
        if (argc >= 0 && info->parameters_count != static_cast<uint8_t>(argc)) {
            continue;
        }
        return Method(info);
    }
    return {};
}

Method Class::GetMethod(std::string_view name, int argc) const {
    if (m_klass == nullptr) {
        return {};
    }
    const auto& api = api::Get();
    if (api.class_get_method_from_name != nullptr && argc >= 0) {
        std::string owned(name);
        if (MethodInfo* info = api.class_get_method_from_name(m_klass, owned.c_str(), argc)) {
            return Method(info);
        }
        return {};
    }
    if (m_klass->_1.methods == nullptr) {
        return {};
    }
    for (uint16_t i = 0; i < m_klass->_2.method_count; ++i) {
        const MethodInfo* info = m_klass->_1.methods[i];
        if (info == nullptr || info->name == nullptr) {
            continue;
        }
        if (name.compare(info->name) != 0) {
            continue;
        }
        if (argc >= 0 && info->parameters_count != static_cast<uint8_t>(argc)) {
            continue;
        }
        return Method(info);
    }
    return {};
}

FieldInfo* Class::FindStaticFieldOfType(const Class& type) const {
    const auto& api = api::Get();
    if (m_klass == nullptr || !type) {
        return nullptr;
    }
    // Field types are matched by name: in recent metadata versions a class
    // Il2CppType stores a TypeDefinitionIndex in `data`, not the Il2CppClass*,
    // so pointer comparison misses every field of a non-generic class.
    const std::string expected = type.FullName();
    auto matches = [&](const Il2CppType* field_type) {
        if (field_type == nullptr) {
            return false;
        }
        if (field_type->data.dummy == type.raw()) {
            return true;
        }
        if (api.type_get_name == nullptr) {
            return false;
        }
        const char* name = api.type_get_name(field_type);
        return name != nullptr && expected == name;
    };

    if (api.class_get_fields != nullptr) {
        void* iterator = nullptr;
        while (FieldInfo* field = api.class_get_fields(m_klass, &iterator)) {
            // FIELD_ATTRIBUTE_STATIC = 0x0010
            if (field->type != nullptr && (field->type->attrs() & 0x0010) != 0 &&
                matches(field->type)) {
                return field;
            }
        }
        return nullptr;
    }
    for (size_t i = 0; i < FieldCount(); ++i) {
        FieldInfo* field = FieldAt(i);
        if (field != nullptr && field->type != nullptr &&
            (field->type->attrs() & 0x0010) != 0 && matches(field->type)) {
            return field;
        }
    }
    return nullptr;
}

Method Class::GetMethodExact(
    const char* name, std::initializer_list<const char*> paramTypes) const {
    const auto& api = api::Get();
    if (m_klass == nullptr || name == nullptr || api.type_get_name == nullptr) {
        return {};
    }
    const int argc = static_cast<int>(paramTypes.size());
    for (uint16_t i = 0; i < m_klass->_2.method_count; ++i) {
        const MethodInfo* info = m_klass->_1.methods[i];
        if (info == nullptr || info->name == nullptr || std::strcmp(info->name, name) != 0) {
            continue;
        }
        if (info->parameters_count != argc) {
            continue;
        }
        bool matches = true;
        int index = 0;
        for (const char* expected : paramTypes) {
            const Il2CppType* parameter = info->parameters[index++];
            const char* actual = parameter != nullptr ? api.type_get_name(parameter) : nullptr;
            if (actual == nullptr) {
                matches = false;
                break;
            }
            std::string_view wanted(expected);
            const bool byref = wanted.ends_with('&');
            if (byref) {
                wanted.remove_suffix(1);
            }
            if (byref != (parameter->byref())) {
                matches = false;
                break;
            }
            const std::string_view actual_name(actual);
            if (wanted.starts_with('*')) {
                // Suffix match for types whose namespace is unknown (declared
                // in an assembly we have no dump for).
                if (!actual_name.ends_with(wanted.substr(1))) {
                    matches = false;
                    break;
                }
            } else if (!actual_name.starts_with(wanted)) {
                // Generic instances carry their arguments in the name; match on
                // the leading type name only.
                matches = false;
                break;
            }
        }
        if (matches) {
            return Method(info);
        }
    }
    return {};
}

size_t Class::FieldCount() const {
    return m_klass != nullptr ? m_klass->_2.field_count : 0;
}

FieldInfo* Class::FieldAt(size_t index) const {
    if (m_klass == nullptr || index >= m_klass->_2.field_count || m_klass->_1.fields == nullptr) {
        return nullptr;
    }
    return &m_klass->_1.fields[index];
}

FieldInfo* Class::GetField(const char* name) const {
    if (m_klass == nullptr || name == nullptr) {
        return nullptr;
    }
    const auto& api = api::Get();
    if (api.class_get_field_from_name != nullptr) {
        return api.class_get_field_from_name(m_klass, name);
    }
    for (uint16_t i = 0; i < m_klass->_2.field_count; ++i) {
        FieldInfo* field = FieldAt(i);
        if (field != nullptr && field->name != nullptr && std::strcmp(field->name, name) == 0) {
            return field;
        }
    }
    return nullptr;
}

void* Class::UnboxedData(const Il2CppObject* object) const {
    if (object == nullptr) {
        return nullptr;
    }
    return const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(object)) + sizeof(Il2CppObject);
}

Il2CppReflectionType* Class::TypeObject() const {
    if (m_klass == nullptr) {
        return nullptr;
    }
    const auto& api = api::Get();
    if (api.type_get_object == nullptr) {
        return nullptr;
    }
    return api.type_get_object(&m_klass->_1.byval_arg);
}

void* Class::StaticFieldAddress(FieldInfo* field) const {
    if (m_klass == nullptr || field == nullptr || m_klass->static_fields == nullptr) {
        return nullptr;
    }
    return static_cast<uint8_t*>(m_klass->static_fields) + field->offset;
}

}  // namespace pha::il2cpp
