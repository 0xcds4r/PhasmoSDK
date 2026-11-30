// Core IL2CPP runtime types.
//
// Layouts are taken from the game's own IDA type database
// (.decompiled/dump/types.json, build "CURSEDHOLLOW") and pinned with
// static_asserts so a wrong assumption fails at compile time, not in game.
#pragma once

#include <cstddef>
#include <cstdint>

namespace pha::il2cpp {

using il2cpp_array_size_t = uint64_t;
using il2cpp_array_lower_bound_t = int32_t;

struct Il2CppClass;
struct Il2CppType;
struct Il2CppImage;
struct Il2CppAssembly;
struct Il2CppObject;
struct MethodInfo;
struct FieldInfo;
struct Il2CppArrayBounds;
struct Il2CppRGCTXData;
struct Il2CppRuntimeInterfaceOffsetPair;
struct Il2CppReflectionType;
struct VirtualInvokeData;

using Il2CppMethodPointer = void (*)();
using InvokerMethod = void (*)();

// ---------------------------------------------------------------------------
// Il2CppObject
// ---------------------------------------------------------------------------
struct Il2CppObject {
    Il2CppClass* klass;
    void* monitor;
};

// ---------------------------------------------------------------------------
// Il2CppType
// ---------------------------------------------------------------------------
enum Il2CppTypeEnum : uint8_t {
    IL2CPP_TYPE_END = 0x00,
    IL2CPP_TYPE_VOID = 0x01,
    IL2CPP_TYPE_BOOLEAN = 0x02,
    IL2CPP_TYPE_CHAR = 0x03,
    IL2CPP_TYPE_I1 = 0x04,
    IL2CPP_TYPE_U1 = 0x05,
    IL2CPP_TYPE_I2 = 0x06,
    IL2CPP_TYPE_U2 = 0x07,
    IL2CPP_TYPE_I4 = 0x08,
    IL2CPP_TYPE_U4 = 0x09,
    IL2CPP_TYPE_I8 = 0x0a,
    IL2CPP_TYPE_U8 = 0x0b,
    IL2CPP_TYPE_R4 = 0x0c,
    IL2CPP_TYPE_R8 = 0x0d,
    IL2CPP_TYPE_STRING = 0x0e,
    IL2CPP_TYPE_PTR = 0x0f,
    IL2CPP_TYPE_BYREF = 0x10,
    IL2CPP_TYPE_VALUETYPE = 0x11,
    IL2CPP_TYPE_CLASS = 0x12,
    IL2CPP_TYPE_VAR = 0x13,
    IL2CPP_TYPE_ARRAY = 0x14,
    IL2CPP_TYPE_GENERICINST = 0x15,
    IL2CPP_TYPE_TYPEDBYREF = 0x16,
    IL2CPP_TYPE_I = 0x18,
    IL2CPP_TYPE_U = 0x19,
    IL2CPP_TYPE_FNPTR = 0x1b,
    IL2CPP_TYPE_OBJECT = 0x1c,
    IL2CPP_TYPE_SZARRAY = 0x1d,
    IL2CPP_TYPE_MVAR = 0x1e,
    IL2CPP_TYPE_CMOD_REQD = 0x1f,
    IL2CPP_TYPE_CMOD_OPT = 0x20,
    IL2CPP_TYPE_INTERNAL = 0x21,
    IL2CPP_TYPE_MODIFIER = 0x40,
    IL2CPP_TYPE_SENTINEL = 0x41,
    IL2CPP_TYPE_PINNED = 0x45,
    IL2CPP_TYPE_ENUM = 0x55,
};

struct Il2CppType {
    union {
        void* dummy;
        // TypeDefinitionIndex, GenericParameterIndex, Il2CppClass*,
        // Il2CppArrayType*, Il2CppGenericClass*, Il2CppGenericMethod* ...
    } data;
    uint32_t bits;

    uint16_t attrs() const { return static_cast<uint16_t>(bits & 0xFFFF); }
    Il2CppTypeEnum type() const { return static_cast<Il2CppTypeEnum>((bits >> 16) & 0xFF); }
    uint8_t num_mods() const { return static_cast<uint8_t>((bits >> 24) & 0x1F); }
    bool byref() const { return ((bits >> 29) & 1) != 0; }
    bool pinned() const { return ((bits >> 30) & 1) != 0; }
    bool valuetype() const { return ((bits >> 31) & 1) != 0; }
};

static_assert(sizeof(Il2CppType) == 0x10, "Il2CppType must be 16 bytes");
static_assert(offsetof(Il2CppType, bits) == 0x08, "Il2CppType::bits offset");

// ---------------------------------------------------------------------------
// Il2CppClass (spit in two halves by the dumper; static_fields and rgctx_data
// live between them)
// ---------------------------------------------------------------------------
struct Il2CppClass_1 {
    Il2CppImage* image;
    void* gc_desc;
    const char* name;
    const char* namespaze;
    Il2CppType byval_arg;
    Il2CppType this_arg;
    Il2CppClass* element_class;
    Il2CppClass* castClass;
    Il2CppClass* declaringType;
    Il2CppClass* parent;
    void* generic_class;
    void* typeMetadataHandle;
    void* interopData;
    Il2CppClass* klass;
    FieldInfo* fields;
    void* events;
    void* properties;
    MethodInfo** methods;
    Il2CppClass** nestedTypes;
    Il2CppClass** implementedInterfaces;
    Il2CppRuntimeInterfaceOffsetPair* interfaceOffsets;
};

struct Il2CppClass_2 {
    Il2CppClass** typeHierarchy;
    void* unity_user_data;
    uint32_t initializationExceptionGCHandle;
    uint32_t cctor_started;
    uint32_t cctor_finished;
    uint32_t _pad0;
    size_t cctor_thread;
    uintptr_t genericContainerHandle;
    uint32_t instance_size;
    uint32_t actualSize;
    uint32_t element_size;
    int32_t native_size;
    uint32_t static_fields_size;
    uint32_t thread_static_fields_size;
    int32_t thread_static_fields_offset;
    uint32_t flags;
    uint32_t token;
    uint16_t method_count;
    uint16_t property_count;
    uint16_t field_count;
    uint16_t event_count;
    uint16_t nested_type_count;
    uint16_t vtable_count;
    uint16_t interfaces_count;
    uint16_t interface_offsets_count;
    uint8_t typeHierarchyDepth;
    uint8_t genericRecursionDepth;
    uint8_t rank;
    uint8_t minimumAlignment;
    uint8_t naturalAligment;
    uint8_t packingSize;
    uint8_t bitflags1;
    uint8_t bitflags2;
};

struct VirtualInvokeData {
    Il2CppMethodPointer methodPtr;
    const MethodInfo* method;
};

struct Il2CppClass {
    Il2CppClass_1 _1;
    void* static_fields;
    Il2CppRGCTXData* rgctx_data;
    Il2CppClass_2 _2;
    VirtualInvokeData vtable[255];
};

static_assert(sizeof(Il2CppClass_1) == 0xB8, "Il2CppClass_1 size");
static_assert(offsetof(Il2CppClass, static_fields) == 0xB8, "static_fields offset");
static_assert(offsetof(Il2CppClass, rgctx_data) == 0xC0, "rgctx_data offset");
static_assert(offsetof(Il2CppClass, _2) == 0xC8, "Il2CppClass_2 offset");
static_assert(offsetof(Il2CppClass, vtable) == 0x138, "vtable offset");
static_assert(offsetof(Il2CppClass_2, method_count) == 0x54, "method_count offset");
static_assert(offsetof(Il2CppClass_2, instance_size) == 0x30, "instance_size offset");
static_assert(offsetof(Il2CppClass_2, genericContainerHandle) == 0x28, "genericContainer offset");
static_assert(sizeof(Il2CppClass_2) == 0x70, "Il2CppClass_2 size");

// Class flags used by the SDK.
enum Il2CppClassFlags : uint32_t {
    TYPE_ATTRIBUTE_VISIBILITY_MASK = 0x00000007,
    TYPE_ATTRIBUTE_INTERFACE = 0x00000020,
    TYPE_ATTRIBUTE_ABSTRACT = 0x00000080,
    TYPE_ATTRIBUTE_SEALED = 0x00000100,
    TYPE_ATTRIBUTE_SPECIAL_NAME = 0x00000400,
};

// ---------------------------------------------------------------------------
// MethodInfo
// ---------------------------------------------------------------------------
struct MethodInfo {
    Il2CppMethodPointer methodPointer;
    Il2CppMethodPointer virtualMethodPointer;
    InvokerMethod invoker_method;
    const char* name;
    Il2CppClass* klass;
    const Il2CppType* return_type;
    const Il2CppType** parameters;
    union {
        const Il2CppRGCTXData* rgctx_data;
        const void* methodMetadataHandle;
    };
    union {
        const void* genericMethod;
        const void* genericContainer;
    };
    uint32_t token;
    uint16_t flags;
    uint16_t iflags;
    uint16_t slot;
    uint8_t parameters_count;
    uint8_t bitflags;
};

static_assert(sizeof(MethodInfo) == 0x58, "MethodInfo size");
static_assert(offsetof(MethodInfo, name) == 0x18, "MethodInfo::name offset");
static_assert(offsetof(MethodInfo, klass) == 0x20, "MethodInfo::klass offset");
static_assert(offsetof(MethodInfo, parameters_count) == 0x52, "MethodInfo::parameters_count offset");

// ---------------------------------------------------------------------------
// FieldInfo
// ---------------------------------------------------------------------------
struct FieldInfo {
    const char* name;
    const Il2CppType* type;
    Il2CppClass* parent;
    int32_t offset;  // for instance fields: offset from object start
    uint32_t token;
};

static_assert(sizeof(FieldInfo) == 0x20, "FieldInfo size");

// ---------------------------------------------------------------------------
// Arrays and strings
// ---------------------------------------------------------------------------
struct Il2CppArrayBounds {
    il2cpp_array_size_t length;
    il2cpp_array_lower_bound_t lower_bound;
};

struct Il2CppArrayBase {
    Il2CppObject object;
    Il2CppArrayBounds* bounds;
    il2cpp_array_size_t max_length;

    il2cpp_array_size_t Length() const { return max_length; }
};

template <typename T>
struct Il2CppArray : Il2CppArrayBase {
    T items[1];

    T* Begin() { return items; }
    T* End() { return items + max_length; }
    T& operator[](il2cpp_array_size_t index) { return items[index]; }
    const T& operator[](il2cpp_array_size_t index) const { return items[index]; }
};

struct Il2CppString {
    Il2CppObject object;
    int32_t length;
    char16_t chars[1];
};

static_assert(offsetof(Il2CppString, length) == 0x10, "Il2CppString::length offset");
static_assert(offsetof(Il2CppString, chars) == 0x14, "Il2CppString::chars offset");

// ---------------------------------------------------------------------------
// Assembly / image
//
// Both are runtime-built structures; only the fields we actually touch are
// modelled. The image pointer inside Il2CppAssembly is resolved at runtime by
// api::Init() (see Api.cpp) instead of being hardcoded, because Unity has
// shuffled this struct between versions.
// ---------------------------------------------------------------------------
struct Il2CppAssembly;

}  // namespace pha::il2cpp
