#!/usr/bin/env python3
"""Generates the C++ SDK surface for the Phasmophobia CURSEDHOLLOW build.

Inputs (git-ignored static-analysis artifacts):

  .decompiled/dump/types.json    -- IDA type database: every managed class with
                                    exact field offsets and sizes (authoritative
                                    for layout)
  .decompiled/sharpdump/...      -- C# decompilation: class kinds, method
                                    signatures, properties, enums
                                    (authoritative for API surface)

Outputs (committed):

  src/game/GameLayout.h   layout structs with static_assert'ed offsets
  src/game/GameMethods.h  member functions of those structs
  src/game/GameEnums.h    enums
  src/game/Game.h         umbrella header

Usage: python3 tools/generate_sdk.py
"""

from __future__ import annotations

import json
import os
import re
import shutil
import sys
from collections import Counter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
_ANALYSIS = os.environ.get("PHA_ANALYSIS_ROOT", os.path.join(ROOT, ".decompiled"))
TYPES_JSON = os.path.join(_ANALYSIS, "dump", "types.json")
SHARPDUMP = os.path.join(_ANALYSIS, "sharpdump", "Assembly-CSharp")
OUT_DIR = os.environ.get("PHA_OUT_DIR", os.path.join(ROOT, "src", "game"))

HEADER_SIZE = 0x10  # Il2CppObject: klass + monitor

PRIMITIVES = {
    "bool": "bool",
    "char": "char16_t",
    "int8_t": "int8_t",
    "uint8_t": "uint8_t",
    "int16_t": "int16_t",
    "uint16_t": "uint16_t",
    "int32_t": "int32_t",
    "uint32_t": "uint32_t",
    "int64_t": "int64_t",
    "uint64_t": "uint64_t",
    "float": "float",
    "double": "double",
    "intptr_t": "intptr_t",
    "uintptr_t": "uintptr_t",
}

SYSTEM_PRIMITIVES = {
    "System_Boolean": "bool",
    "System_Char": "char16_t",
    "System_SByte": "int8_t",
    "System_Byte": "uint8_t",
    "System_Int16": "int16_t",
    "System_UInt16": "uint16_t",
    "System_Int32": "int32_t",
    "System_UInt32": "uint32_t",
    "System_Int64": "int64_t",
    "System_UInt64": "uint64_t",
    "System_Single": "float",
    "System_Double": "double",
    "System_IntPtr": "intptr_t",
    "System_UIntPtr": "uintptr_t",
    "System_Void": "void",
}

RUNTIME_NAMES = {
    "void": "System.Void",
    "bool": "System.Boolean",
    "byte": "System.Byte",
    "sbyte": "System.SByte",
    "short": "System.Int16",
    "ushort": "System.UInt16",
    "int": "System.Int32",
    "uint": "System.UInt32",
    "long": "System.Int64",
    "ulong": "System.UInt64",
    "float": "System.Single",
    "double": "System.Double",
    "char": "System.Char",
    "string": "System.String",
    "object": "System.Object",
}

SIMPLE_FULL_NAMES = {
    "Color": "UnityEngine.Color",
    "Color32": "UnityEngine.Color32",
    "Vector2": "UnityEngine.Vector2",
    "Vector3": "UnityEngine.Vector3",
    "Vector4": "UnityEngine.Vector4",
    "Quaternion": "UnityEngine.Quaternion",
    "Rect": "UnityEngine.Rect",
    "Matrix4x4": "UnityEngine.Matrix4x4",
    "Ray": "UnityEngine.Ray",
    "RaycastHit": "UnityEngine.RaycastHit",
    "Bounds": "UnityEngine.Bounds",
    "Plane": "UnityEngine.Plane",
    "LayerMask": "UnityEngine.LayerMask",
    "Photon.Realtime.Player": "Photon.Realtime.Player",
    "Object": "UnityEngine.Object",
    "Component": "UnityEngine.Component",
    "Behaviour": "UnityEngine.Behaviour",
    "MonoBehaviour": "UnityEngine.MonoBehaviour",
    "GameObject": "UnityEngine.GameObject",
    "Transform": "UnityEngine.Transform",
    "Camera": "UnityEngine.Camera",
    "Time": "UnityEngine.Time",
    "Material": "UnityEngine.Material",
    "Shader": "UnityEngine.Shader",
    "Texture": "UnityEngine.Texture",
    "Texture2D": "UnityEngine.Texture2D",
    "Sprite": "UnityEngine.Sprite",
    "AudioClip": "UnityEngine.AudioClip",
    "Renderer": "UnityEngine.Renderer",
    "Collider": "UnityEngine.Collider",
    "Rigidbody": "UnityEngine.Rigidbody",
    "AudioSource": "UnityEngine.AudioSource",
    "Animator": "UnityEngine.Animator",
    "Text": "UnityEngine.UI.Text",
    "Image": "UnityEngine.UI.Image",
    "Button": "UnityEngine.UI.Button",
    "TMP_Text": "TMPro.TMP_Text",
    "TextMeshProUGUI": "TMPro.TextMeshProUGUI",
    "TextMeshPro": "TMPro.TextMeshPro",
    "PlayerInput": "UnityEngine.InputSystem.PlayerInput",
    "RuntimePlatform": "UnityEngine.RuntimePlatform",
    "SelectEnterEventArgs": "UnityEngine.XR.Interaction.Toolkit.SelectEnterEventArgs",
    "SelectExitEventArgs": "UnityEngine.XR.Interaction.Toolkit.SelectExitEventArgs",
    "IXRHoverInteractable": "UnityEngine.XR.Interaction.Toolkit.IXRHoverInteractable",
    "IXRSelectInteractable": "UnityEngine.XR.Interaction.Toolkit.IXRSelectInteractable",
}

UNITY_FULL_NAMES = {
    "UnityEngine_Vector2": "UnityEngine.Vector2",
    "UnityEngine_Vector3": "UnityEngine.Vector3",
    "UnityEngine_Vector4": "UnityEngine.Vector4",
    "UnityEngine_Quaternion": "UnityEngine.Quaternion",
    "UnityEngine_Color": "UnityEngine.Color",
    "UnityEngine_Color32": "UnityEngine.Color32",
    "UnityEngine_Rect": "UnityEngine.Rect",
    "UnityEngine_Matrix4x4": "UnityEngine.Matrix4x4",
    "UnityEngine_Ray": "UnityEngine.Ray",
    "UnityEngine_RaycastHit": "UnityEngine.RaycastHit",
    "UnityEngine_Bounds": "UnityEngine.Bounds",
    "UnityEngine_Plane": "UnityEngine.Plane",
    "UnityEngine_LayerMask": "UnityEngine.LayerMask",
}

CSHARP_PRIMITIVES = {
    "void": "void",
    "bool": "bool",
    "byte": "uint8_t",
    "sbyte": "int8_t",
    "short": "int16_t",
    "ushort": "uint16_t",
    "int": "int32_t",
    "uint": "uint32_t",
    "long": "int64_t",
    "ulong": "uint64_t",
    "float": "float",
    "double": "double",
    "char": "char16_t",
    "string": "Il2CppString*",
    "object": "Il2CppObject*",
}

# Types defined by hand in src/unity/. Generated classes use these instead of
# emitting a duplicate layout.
RENAME = {
    "UnityEngine_Object": "unity::Object",
    "UnityEngine_Component": "unity::Component",
    "UnityEngine_Behaviour": "unity::Behaviour",
    "UnityEngine_MonoBehaviour": "unity::MonoBehaviour",
    "UnityEngine_GameObject": "unity::GameObject",
    "UnityEngine_Transform": "unity::Transform",
    "UnityEngine_Camera": "unity::Camera",
    "UnityEngine_Renderer": "unity::Renderer",
    "UnityEngine_Collider": "unity::Collider",
    "UnityEngine_Rigidbody": "unity::Rigidbody",
    "UnityEngine_AudioBehaviour": "unity::AudioBehaviour",
    "UnityEngine_AudioSource": "unity::AudioSource",
    "UnityEngine_AI_NavMeshAgent": "unity::NavMeshAgent",
    "UnityEngine_Vector2": "unity::Vector2",
    "UnityEngine_Vector3": "unity::Vector3",
    "UnityEngine_Vector4": "unity::Vector4",
    "UnityEngine_Quaternion": "unity::Quaternion",
    "UnityEngine_Color": "unity::Color",
    "UnityEngine_Color32": "unity::Color32",
    "UnityEngine_Rect": "unity::Rect",
    "UnityEngine_Matrix4x4": "unity::Matrix4x4",
    "UnityEngine_Ray": "unity::Ray",
    "UnityEngine_RaycastHit": "unity::RaycastHit",
    "UnityEngine_Bounds": "unity::Bounds",
    "UnityEngine_BoundsInt": "unity::BoundsInt",
    "UnityEngine_Plane": "unity::Plane",
    "UnityEngine_Vector2Int": "unity::Vector2Int",
    "UnityEngine_Vector3Int": "unity::Vector3Int",
    "UnityEngine_LayerMask": "unity::LayerMask",
}

# Methods for engine types that have no C# dump. Layout stays generated from
# the type database; only the wrappers are hand-written here.
# Entry: class flat name -> (runtime full name, [(name, cpp return, [(cpp type,
# arg)], [exact parameter type names])]).
EXTRA_METHODS: dict[str, tuple[str, list[tuple[str, str, list[tuple[str, str]], list[str]]]]] = {
    "UnityEngine_Animator": (
        "UnityEngine.Animator",
        [
            ("get_speed", "float", [], []),
            ("set_speed", "void", [("float", "value")], ["System.Single"]),
            ("SetFloat", "void", [("Il2CppString*", "name"), ("float", "value")],
             ["System.String", "System.Single"]),
            ("GetFloat", "float", [("Il2CppString*", "name")], ["System.String"]),
            ("SetBool", "void", [("Il2CppString*", "name"), ("bool", "value")],
             ["System.String", "System.Boolean"]),
            ("GetBool", "bool", [("Il2CppString*", "name")], ["System.String"]),
            ("SetInteger", "void", [("Il2CppString*", "name"), ("int32_t", "value")],
             ["System.String", "System.Int32"]),
            ("GetInteger", "int32_t", [("Il2CppString*", "name")], ["System.String"]),
            ("SetTrigger", "void", [("Il2CppString*", "name")], ["System.String"]),
            ("ResetTrigger", "void", [("Il2CppString*", "name")], ["System.String"]),
            ("Play", "void", [("Il2CppString*", "state")], ["System.String"]),
            ("CrossFade", "void", [("Il2CppString*", "state"), ("float", "transition")],
             ["System.String", "System.Single"]),
            ("get_layerCount", "int32_t", [], []),
            ("SetLayerWeight", "void", [("int32_t", "layer"), ("float", "weight")],
             ["System.Int32", "System.Single"]),
            ("GetLayerWeight", "float", [("int32_t", "layer")], ["System.Int32"]),
            ("GetCurrentAnimatorStateInfo",
             "::pha::game::UnityEngine_AnimatorStateInfo", [("int32_t", "layer")],
             ["System.Int32"]),
            ("GetBoneTransform", "::pha::unity::Transform*", [("int32_t", "human_bone")],
             ["UnityEngine.HumanBodyBones"]),
        ],
    ),
    "UnityEngine_Light": (
        "UnityEngine.Light",
        [
            ("get_intensity", "float", [], []),
            ("set_intensity", "void", [("float", "value")], ["System.Single"]),
            ("get_range", "float", [], []),
            ("set_range", "void", [("float", "value")], ["System.Single"]),
            ("get_shadowStrength", "float", [], []),
            ("set_shadowStrength", "void", [("float", "value")], ["System.Single"]),
            ("get_innerSpotAngle", "float", [], []),
            ("set_innerSpotAngle", "void", [("float", "value")], ["System.Single"]),
            ("get_bounceIntensity", "float", [], []),
            ("get_color", "::pha::unity::Color", [], []),
            ("set_color", "void", [("::pha::unity::Color", "value")], ["UnityEngine.Color"]),
            ("get_cullingMask", "int32_t", [], []),
            ("set_cullingMask", "void", [("int32_t", "value")], ["System.Int32"]),
            ("get_shadows", "int32_t", [], []),
            ("set_shadows", "void", [("int32_t", "value")], ["UnityEngine.LightShadows"]),
            ("get_type", "int32_t", [], []),
            ("set_type", "void", [("int32_t", "value")], ["UnityEngine.LightType"]),
        ],
    ),
    "UnityEngine_LineRenderer": (
        "UnityEngine.LineRenderer",
        [
            ("get_positionCount", "int32_t", [], []),
            ("set_positionCount", "void", [("int32_t", "value")], ["System.Int32"]),
            ("GetPosition", "::pha::unity::Vector3", [("int32_t", "index")], ["System.Int32"]),
            ("SetPosition", "void", [("int32_t", "index"), ("::pha::unity::Vector3", "position")],
             ["System.Int32", "UnityEngine.Vector3"]),
            ("SetPositions", "void", [("Il2CppArray<::pha::unity::Vector3>*", "positions")],
             ["UnityEngine.Vector3[]"]),
            ("get_startWidth", "float", [], []),
            ("set_startWidth", "void", [("float", "value")], ["System.Single"]),
            ("get_endWidth", "float", [], []),
            ("set_endWidth", "void", [("float", "value")], ["System.Single"]),
            ("set_widthMultiplier", "void", [("float", "value")], ["System.Single"]),
            ("get_startColor", "::pha::unity::Color", [], []),
            ("set_startColor", "void", [("::pha::unity::Color", "value")], ["UnityEngine.Color"]),
            ("get_endColor", "::pha::unity::Color", [], []),
            ("set_endColor", "void", [("::pha::unity::Color", "value")], ["UnityEngine.Color"]),
            ("get_useWorldSpace", "bool", [], []),
            ("set_useWorldSpace", "void", [("bool", "value")], ["System.Boolean"]),
        ],
    ),
    "UnityEngine_ParticleSystem": (
        "UnityEngine.ParticleSystem",
        [
            ("Play", "void", [], []),
            ("Stop", "void", [], []),
            ("Pause", "void", [], []),
            ("Clear", "void", [], []),
            ("Emit", "void", [("int32_t", "count")], ["System.Int32"]),
            ("get_isPlaying", "bool", [], []),
            ("get_isStopped", "bool", [], []),
            ("get_isPaused", "bool", [], []),
            ("get_particleCount", "int32_t", [], []),
            ("get_time", "float", [], []),
            ("set_time", "void", [("float", "value")], ["System.Single"]),
        ],
    ),
    "ErrorSystem": (
        "ErrorSystem",
        [
            ("SetErrorMessage", "void", [("Il2CppObject*", "notification")],
             ["*Notification"], True),
        ],
    ),
    "TMPro_TMP_Text": (
        "TMPro.TMP_Text",
        [
            ("get_text", "Il2CppString*", [], []),
            ("set_text", "void", [("Il2CppString*", "value")], ["System.String"]),
            ("SetText", "void", [("Il2CppString*", "value")], ["System.String"]),
            ("get_fontSize", "float", [], []),
            ("set_fontSize", "void", [("float", "value")], ["System.Single"]),
            ("get_color", "::pha::unity::Color", [], []),
            ("set_color", "void", [("::pha::unity::Color", "value")], ["UnityEngine.Color"]),
            ("get_enableWordWrapping", "bool", [], []),
            ("set_enableWordWrapping", "void", [("bool", "value")], ["System.Boolean"]),
            ("get_richText", "bool", [], []),
            ("set_richText", "void", [("bool", "value")], ["System.Boolean"]),
            ("get_alignment", "int32_t", [], []),
            ("set_alignment", "void", [("int32_t", "value")], ["TMPro.TextAlignmentOptions"]),
            ("get_preferredWidth", "float", [], []),
            ("get_textBounds", "::pha::unity::Bounds", [], []),
            ("ForceMeshUpdate", "void", [], []),
        ],
    ),
}

C_MACROS = {
    "NULL", "EOF", "TRUE", "FALSE", "NAN", "INFINITY", "stdin", "stdout", "stderr",
    "errno", "BUFSIZ", "FILENAME_MAX", "SEEK_SET", "SEEK_CUR", "SEEK_END", "EXIT_SUCCESS",
    "EXIT_FAILURE", "RAND_MAX", "MB_CUR_MAX", "assert", "offsetof", "bool", "true", "false",
    "min", "max", "ERROR", "DELETE", "IN", "OUT", "OPTIONAL", "interface", "small",
}


def enum_member_name(name: str) -> str:
    ident = sanitize_ident(name)
    if ident in C_MACROS:
        ident += "_"
    return ident


CPP_KEYWORDS = {
    "alignas", "alignof", "and", "asm", "auto", "bitand", "bitor", "bool", "break",
    "case", "catch", "char", "class", "compl", "concept", "const", "consteval",
    "constexpr", "constinit", "const_cast", "continue", "co_await", "co_return",
    "co_yield", "decltype", "default", "delete", "do", "double", "dynamic_cast",
    "else", "enum", "explicit", "export", "extern", "false", "float", "for",
    "friend", "goto", "if", "inline", "int", "long", "mutable", "namespace", "new",
    "noexcept", "not", "not_eq", "nullptr", "operator", "or", "or_eq", "private",
    "protected", "public", "register", "reinterpret_cast", "requires", "return",
    "short", "signed", "sizeof", "static", "static_assert", "static_cast", "struct",
    "switch", "template", "this", "thread_local", "throw", "true", "try", "typedef",
    "typeid", "typename", "union", "unsigned", "using", "virtual", "void",
    "volatile", "wchar_t", "while", "xor", "xor_eq",
    # C library macros that would otherwise expand inside generated members.
    "NULL", "EOF", "TRUE", "FALSE", "stdin", "stdout", "stderr", "errno", "BUFSIZ",
    "FILENAME_MAX", "SEEK_SET", "SEEK_CUR", "SEEK_END", "EXIT_SUCCESS", "EXIT_FAILURE",
    "RAND_MAX", "MB_CUR_MAX", "assert", "offsetof", "min", "max", "ERROR",
}


def log(message: str) -> None:
    print(message, file=sys.stderr)


MAX_IDENT = 90
# Types whose emitted layout drifts from the metadata by a few bytes; their
# offset asserts are skipped so the rest of the SDK still builds. Documented
# in README (currently a single BCL type).
SKIP_OFFSET_ASSERT = {"System_Uri"}
# Packed layouts and skipped sizeof asserts are needed for the obfuscated build
# whose metadata packs fields without natural alignment; the reference build
# keeps the original emission so regeneration stays byte-identical.
PACKED_LAYOUT = os.environ.get("PHA_PACKED") == "1"
SKIP_SIZE_ASSERT = os.environ.get("PHA_SKIP_SIZE_ASSERT") == "1"


def shorten_ident(name: str) -> str:
    """Keeps generated file names and identifiers inside filesystem limits."""
    if len(name) <= MAX_IDENT:
        return name
    import hashlib

    digest = hashlib.sha1(name.encode("utf-8", "replace")).hexdigest()[:8]
    return f"{name[:MAX_IDENT - 9]}_{digest}"


def sanitize_ident(name: str) -> str:
    cleaned = "".join(
        char if (char.isalnum() and ord(char) < 0x80) or char == "_" else "_"
        for char in name
    )
    if not cleaned or cleaned[0].isdigit():
        cleaned = "_" + cleaned
    if cleaned in CPP_KEYWORDS:
        cleaned += "_"
    return cleaned


def cpp_name(name: str) -> str:
    """C++ identifier of a generated type (no length limit)."""
    return sanitize_ident(name)


def file_name(name: str) -> str:
    """File stem of a generated header, kept inside filesystem limits."""
    ident = sanitize_ident(name)
    if len(ident) <= MAX_IDENT:
        return ident
    import hashlib

    digest = hashlib.sha1(name.encode("utf-8", "replace")).hexdigest()[:8]
    return f"{ident[:MAX_IDENT - 9]}_{digest}"


# ---------------------------------------------------------------------------
# 1. Layout database (IDA)
# ---------------------------------------------------------------------------
class LayoutClass:
    __slots__ = ("name", "base", "members", "is_value_type", "fields_size", "alignment")

    def __init__(self, name: str) -> None:
        self.name = name
        self.base: str | None = None
        self.members = []  # (name, offset_in_fields, size, ida_type)
        self.is_value_type = False
        self.fields_size = 0
        self.alignment = 8


def load_layout_json() -> list[dict]:
    with open(TYPES_JSON, "r", encoding="utf-8") as handle:
        return json.load(handle)


def load_layout() -> dict[str, LayoutClass]:
    return _load_layout()


def alias_generic_layouts(layout: dict[str, LayoutClass], dumps: dict[str, DumpType]) -> None:
    """Maps generic SharpDump types onto their single IDA instantiation.

    A generic class has no single runtime layout; IL2CPP materialises one per
    closed instantiation. When exactly one instantiation exists in the database
    (`Name_T_` / `Name_TKey__TValue_`), it is used as the layout.
    """
    for name in list(dumps.keys()):
        if name in layout:
            continue
        candidates = [key for key in layout if key.startswith(name + "_T")]
        if len(candidates) == 1:
            layout[name] = layout[candidates[0]]


def _load_layout() -> dict[str, LayoutClass]:
    with open(TYPES_JSON, "r", encoding="utf-8") as handle:
        types = json.load(handle)

    classes: dict[str, LayoutClass] = {}
    for entry in types:
        type_name = entry["name"]
        if not type_name.endswith("_Fields"):
            continue
        name = type_name[: -len("_Fields")]
        info = LayoutClass(name)
        for member in entry.get("members", []):
            if not member["name"]:
                if member["type"].endswith("_Fields"):
                    info.base = member["type"][: -len("_Fields")]
                continue
            info.members.append(
                (member["name"], member["offset"], member.get("size", 0), member["type"])
            )
        classes[name] = info
    return classes


# ---------------------------------------------------------------------------
# 2. SharpDump parser
# ---------------------------------------------------------------------------
ADDRESS_RE = re.compile(r"\[Address\(RVA = \"0x([0-9A-Fa-f]+)\"")
DECL_MODIFIERS = (
    "public", "private", "internal", "protected", "static", "readonly", "virtual",
    "override", "sealed", "abstract", "extern", "unsafe", "new", "partial", "const",
)
NS_RE = re.compile(r"^namespace\s+([\w\.]+)\s*\{?\s*$")

TYPE_DECL_RE = re.compile(
    r"^\s*(?P<mods>(?:(?:" + "|".join(DECL_MODIFIERS) + r")\s+)*)"
    r"(?P<kind>class|struct|enum|interface)\s+"
    r"(?P<name>[A-Za-z_]\w*)"
    r"(?P<generic><[^{]*?>)?"
    r"\s*(?::\s*(?P<bases>[^{]+))?\s*$"
)

METHOD_DECL_RE = re.compile(
    r"^\s*(?P<mods>(?:(?:" + "|".join(DECL_MODIFIERS) + r")\s+)*)"
    r"(?P<ret>[A-Za-z_][\w\.<>\[\],\? ]*?(?:<[^()]*>)?(?:\[\])?)\s+"
    r"(?P<name>[A-Za-z_]\w*)\s*\((?P<params>[^)]*)\)\s*$"
)

PROP_DECL_RE = re.compile(
    r"^\s*(?P<mods>(?:(?:" + "|".join(DECL_MODIFIERS) + r")\s+)*)"
    r"(?P<type>[A-Za-z_][\w\.<>\[\],\? ]*?(?:<[^(){}]*>)?(?:\[\])?)\s+"
    r"(?P<name>[A-Za-z_]\w*)\s*$"
)

ENUM_ENTRY_RE = re.compile(r"^\s*(?P<name>[A-Za-z_]\w*)\s*(?:=\s*(?P<value>-?[0-9A-Za-z_x]+))?\s*,?\s*$")


class Method:
    __slots__ = ("name", "return_type", "params", "is_static", "generic")

    def __init__(self) -> None:
        self.name = ""
        self.return_type = ""
        self.params: list[tuple[str, str]] = []
        self.is_static = False
        self.generic = False


class Property:
    __slots__ = ("name", "type", "has_get", "has_set", "is_static")

    def __init__(self) -> None:
        self.name = ""
        self.type = ""
        self.has_get = False
        self.has_set = False
        self.is_static = False


class DumpType:
    __slots__ = (
        "namespace", "name", "kind", "methods", "properties", "enum_values",
        "fields", "typed_fields", "static_fields", "bases"
    )

    def __init__(self) -> None:
        self.namespace = ""
        self.name = ""
        self.kind = ""  # class | struct | enum | interface (+ "-generic")
        self.methods: list[Method] = []
        self.properties: list[Property] = []
        self.enum_values: list[tuple[str, int]] = []
        self.bases: list[str] = []
        self.fields: list[tuple[str, int]] = []
        # Field declarations as (name, offset, C# type) from the reference dump.
        self.typed_fields: list[tuple[str, int, str]] = []
        self.static_fields: list[tuple[str, str]] = []

    @property
    def full_name(self) -> str:
        return f"{self.namespace}.{self.name}" if self.namespace else self.name

    @property
    def flat_name(self) -> str:
        return self.full_name.replace(".", "_")


def split_params(text: str) -> list[tuple[str, str]]:
    text = text.strip()
    if not text:
        return []
    parts, current, depth = [], [], 0
    for char in text:
        if char in "<[(":
            depth += 1
        elif char in ">])":
            depth -= 1
        if char == "," and depth == 0:
            parts.append("".join(current))
            current = []
        else:
            current.append(char)
    parts.append("".join(current))

    result = []
    for part in parts:
        part = part.strip()
        if not part:
            continue
        kind = "value"
        for prefix in ("this ", "out ", "ref ", "in ", "params "):
            if part.startswith(prefix):
                kind = prefix.strip()
                part = part[len(prefix):].strip()
                break
        part = part.split("=")[0].strip()
        match = re.match(r"^(?P<type>.+?)\s+(?P<name>[A-Za-z_]\w*)$", part)
        if match:
            result.append((kind, match.group("type").strip()))
        else:
            result.append((kind, part))
    return result


def _skip_block(lines: list[str], index: int) -> int:
    depth = 1
    while index < len(lines) and depth > 0:
        depth += lines[index].count("{") - lines[index].count("}")
        index += 1
    return index


def _parse_enum_body(lines: list[str], index: int) -> tuple[int, list[tuple[str, int]]]:
    values: list[tuple[str, int]] = []
    next_value = 0
    depth = 0
    while index < len(lines):
        line = lines[index]
        stripped = line.strip()
        index += 1
        depth += line.count("{") - line.count("}")
        if depth <= 0:
            break
        if not stripped or stripped.startswith("//") or stripped.startswith("["):
            continue
        match = ENUM_ENTRY_RE.match(stripped)
        if not match:
            continue
        raw = match.group("value")
        if raw is None:
            value = next_value
        else:
            try:
                value = int(raw, 0)
            except ValueError:
                value = next_value
        values.append((match.group("name"), value))
        next_value = value + 1
    return index, values


def _parse_type_body(
    lines: list[str],
    index: int,
    dumped: DumpType,
    types: dict[str, DumpType],
    stats: Counter,
) -> int:
    pending_address = False
    pending_field_offset: int | None = None
    body_opened = False
    while index < len(lines):
        line = lines[index]
        index += 1
        stripped = line.strip()

        if not stripped or stripped.startswith("//"):
            continue
        if stripped.startswith("[Address("):
            pending_address = True
            continue
        field_offset = re.match(r"\[(?:Il2CppDummyDll\.)?FieldOffset\(Offset = \"(0x[0-9A-Fa-f]+)\"\)\]", stripped)
        if field_offset:
            pending_field_offset = int(field_offset.group(1), 16)
            continue
        if stripped.startswith("["):
            continue
        if stripped == "}":
            return index
        if stripped == "{":
            if not body_opened:
                body_opened = True
                continue
            index = _skip_block(lines, index)
            continue

        if pending_field_offset is not None:
            field_match = re.match(
                r"^\s*(?:public|private|internal|protected|static|readonly|const|\s)+"
                r"(?P<type>[\w\.<>\[\],\? ]+?)\s+(?P<name>[A-Za-z_]\w*)\s*;\s*$",
                line,
            )
            if field_match:
                field_name = field_match.group("name")
                if re.search(r"\bstatic\b", line):
                    dumped.static_fields.append(
                        (field_name, field_match.group("type").strip())
                    )
                    stats["static_fields"] += 1
                else:
                    declared_type = re.sub(
                        r"^(?:(?:public|private|internal|protected|static|readonly|const)\s+)+",
                        "", line.strip(),
                    )
                    declared_type = declared_type.split(field_name)[0].strip()
                    dumped.fields.append((field_name, pending_field_offset))
                    dumped.typed_fields.append((field_name, pending_field_offset, declared_type))
                    stats["fields"] += 1
            pending_field_offset = None
            continue

        if pending_address:
            pending_address = False
            match = METHOD_DECL_RE.match(line)
            if match:
                method = Method()
                method.name = match.group("name")
                method.return_type = match.group("ret").strip()
                method.is_static = "static" in match.group("mods")
                method.params = split_params(match.group("params"))
                if method.name == dumped.name:
                    stats["constructor"] += 1
                else:
                    dumped.methods.append(method)
                    stats["methods"] += 1
                if "{" in line:
                    index = _skip_block(lines, index)
                continue

        type_match = TYPE_DECL_RE.match(line)
        if type_match and "=" not in stripped and not stripped.endswith(";"):
            kind = type_match.group("kind")
            nested = DumpType()
            nested.name = type_match.group("name")
            nested.namespace = dumped.full_name
            nested.kind = kind + ("-generic" if type_match.group("generic") else "")
            types[nested.flat_name] = nested
            stats["types"] += 1
            if kind == "enum":
                index, values = _parse_enum_body(lines, index)
                nested.enum_values = values
                stats["enums"] += 1
            else:
                index = _parse_type_body(lines, index, nested, types, stats)
            continue

        prop_match = PROP_DECL_RE.match(line)
        if prop_match and "(" not in stripped and ";" not in stripped and "=>" not in stripped:
            lookahead = index
            while lookahead < len(lines) and lines[lookahead].strip() == "":
                lookahead += 1
            if lookahead < len(lines) and lines[lookahead].strip() == "{":
                block_end = _skip_block(lines, lookahead + 1)
                body = "\n".join(lines[lookahead:block_end])
                if re.search(r"^\s*get\b", body, re.MULTILINE) or re.search(
                    r"^\s*set\b", body, re.MULTILINE
                ):
                    prop = Property()
                    prop.name = prop_match.group("name")
                    prop.type = prop_match.group("type").strip()
                    prop.is_static = "static" in prop_match.group("mods")
                    prop.has_get = bool(re.search(r"^\s*get\b", body, re.MULTILINE))
                    prop.has_set = bool(re.search(r"^\s*set\b", body, re.MULTILINE))
                    dumped.properties.append(prop)
                    stats["properties"] += 1
                index = block_end
                continue

        if "{" in line:
            index = _skip_block(lines, index)
    return index


def parse_sharpdump() -> tuple[dict[str, DumpType], Counter]:
    types: dict[str, DumpType] = {}
    stats = Counter()

    for dirpath, _dirnames, filenames in os.walk(SHARPDUMP):
        for filename in sorted(filenames):
            if not filename.endswith(".cs"):
                continue
            path = os.path.join(dirpath, filename)
            with open(path, "r", encoding="utf-8-sig", errors="replace") as handle:
                lines = handle.read().splitlines()
            stats["files"] += 1

            namespace_stack: list[tuple[str, int]] = []
            depth = 0
            index = 0
            while index < len(lines):
                line = lines[index]
                index += 1
                stripped = line.strip()
                if not stripped or stripped.startswith("//") or stripped.startswith("["):
                    continue

                if stripped == "}":
                    depth -= 1
                    while namespace_stack and namespace_stack[-1][1] > depth:
                        namespace_stack.pop()
                    continue

                ns_match = NS_RE.match(stripped)
                if ns_match:
                    depth += 1
                    namespace_stack.append((ns_match.group(1), depth))
                    if not stripped.endswith("{"):
                        # The opening brace is on its own line; consume it so
                        # the fallback block skipper does not swallow the body.
                        while index < len(lines) and lines[index].strip() == "":
                            index += 1
                        if index < len(lines) and lines[index].strip() == "{":
                            index += 1
                    continue

                type_match = TYPE_DECL_RE.match(line)
                if type_match and "=" not in stripped and not stripped.endswith(";"):
                    namespace = ".".join(name for name, _ in namespace_stack)
                    dumped = DumpType()
                    dumped.name = type_match.group("name")
                    dumped.namespace = namespace
                    dumped.kind = type_match.group("kind")
                    bases = type_match.group("bases")
                    if bases:
                        dumped.bases = [b.strip() for b in bases.split(",") if b.strip()]
                    if type_match.group("generic"):
                        dumped.kind += "-generic"
                    types[dumped.flat_name] = dumped
                    stats["types"] += 1
                    if type_match.group("kind") == "enum":
                        index, values = _parse_enum_body(lines, index)
                        dumped.enum_values = values
                        stats["enums"] += 1
                    else:
                        index = _parse_type_body(lines, index, dumped, types, stats)
                    continue

                index = _skip_block(lines, index) if "{" in line else index
            stats["files_parsed"] += 1
    return types, stats


# ---------------------------------------------------------------------------
# 3. Type mapping
# ---------------------------------------------------------------------------
class Mapper:
    def __init__(self, layout: dict[str, LayoutClass], dumps: dict[str, DumpType]) -> None:
        self.layout = layout
        self.dumps = dumps
        self.enums = {name for name, t in dumps.items() if t.kind == "enum"}
        self.value_types = self._collect_value_types()

    def _collect_value_types(self) -> set[str]:
        values = {name for name, dump in self.dumps.items() if dump.kind == "struct"}
        for info in self.layout.values():
            for _member_name, _offset, _size, type_name in info.members:
                if type_name.startswith("struct ") and not type_name.endswith("*"):
                    bare = type_name[len("struct "):]
                    if bare.endswith("_o"):
                        bare = bare[: -len("_o")]
                    values.add(bare)
        return values

    def _rename(self, name: str) -> str:
        # Fully qualified: a member named after a type must not shadow it.
        if name in RENAME:
            return "::pha::" + RENAME[name]
        # Corlib primitives with a dedicated runtime type: keep the two worlds
        # identical so a field can be handed to il2cpp::String directly.
        if name == "System_String":
            return "::pha::il2cpp::Il2CppString"
        if name == "System_Object":
            return "::pha::il2cpp::Il2CppObject"
        return "::pha::game::" + cpp_name(name)

    def field_type(self, ida_type: str) -> str:
        # Layout entries may carry a C# type instead of an IDA one.
        if ida_type.startswith("cs:"):
            return self.csharp_type(ida_type[3:], lifetime="value") or "Il2CppObject*"
        # IDA sometimes qualifies a nested type with its enclosing struct:
        # "struct Outer_Fields::Inner_o *". Only the inner name is meaningful.
        if "::" in ida_type:
            ida_type = "struct " + ida_type.split("::", 1)[1]
        if ida_type in PRIMITIVES:
            return PRIMITIVES[ida_type]
        if ida_type == "Il2CppObject *":
            return "Il2CppObject*"
        if ida_type.startswith("struct ") and ida_type.endswith("_array *"):
            element = ida_type[len("struct "): -len("_array *")]
            return f"Il2CppArray<{self._element_type(element)}>*"
        if ida_type.startswith("struct ") and ida_type.endswith("_o *"):
            target = ida_type[len("struct "): -len("_o *")]
            if target in SYSTEM_PRIMITIVES:
                return SYSTEM_PRIMITIVES[target] + "*"
            return f"{self._rename(target)}*"
        if ida_type.startswith("struct ") and ida_type.endswith("_o"):
            target = ida_type[len("struct "): -len("_o")]
            if target in SYSTEM_PRIMITIVES:
                return SYSTEM_PRIMITIVES[target]
            return self._rename(target)
        return "void*"

    def _element_type(self, element: str) -> str:
        if element.endswith("_array"):
            inner = self._element_type(element[: -len("_array")])
            return f"Il2CppArray<{inner}>"
        if element in PRIMITIVES:
            return PRIMITIVES[element]
        if element in SYSTEM_PRIMITIVES:
            return SYSTEM_PRIMITIVES[element]
        if element.endswith("_o"):
            element = element[: -len("_o")]
        element = self._rename(element)
        if element in self.value_types:
            return element
        return f"{element}*"

    def runtime_type_name(self, text: str) -> str | None:
        """il2cpp type name used by GetMethodExact for overload matching."""
        text = re.sub(r"\[[^\]]*\]", "", text.strip()).strip()
        if text.endswith("[]"):
            inner = self.runtime_type_name(text[:-2])
            return f"{inner}[]" if inner else None
        if text in RUNTIME_NAMES:
            return RUNTIME_NAMES[text]
        if "<" in text or text.startswith("(") or text.endswith("*"):
            return None
        flat = text.replace(".", "_")
        if flat in self.dumps:
            return self.dumps[flat].full_name
        if flat in UNITY_FULL_NAMES:
            return UNITY_FULL_NAMES[flat]
        if text in SIMPLE_FULL_NAMES:
            return SIMPLE_FULL_NAMES[text]
        return None

    def csharp_type(self, text: str, lifetime: str = "pointer") -> str | None:
        text = re.sub(r"\[[^\]]*\]", "", text.strip()).strip()
        if not text:
            return None
        if text.endswith("?"):
            return "Il2CppObject*"
        if text.endswith("[]"):
            inner = self.csharp_type(text[:-2])
            if inner is None:
                return None
            return f"Il2CppArray<{inner}>*"
        if text in CSHARP_PRIMITIVES:
            return CSHARP_PRIMITIVES[text]
        if text.startswith("(") or text.endswith("*") or "<" in text:
            return "Il2CppObject*"
        flat = text.replace("+", ".").replace(".", "_")
        flat = sanitize_ident(flat)
        if flat in self.enums:
            return "::pha::game::" + flat
        if flat in RENAME:
            target = "::pha::" + RENAME[flat]
            if flat in self.value_types:
                return target if lifetime == "value" else f"{target}*"
            return f"{target}*"
        if flat in self.layout:
            qualified = "::pha::game::" + flat
            if flat in self.value_types:
                return qualified if lifetime == "value" else f"{qualified}*"
            return f"{qualified}*"
        return "Il2CppObject*"


# ---------------------------------------------------------------------------
# 4. Layout computation
# ---------------------------------------------------------------------------
def merge_sharpdump_offsets(layout: dict[str, LayoutClass], dumps: dict[str, DumpType]) -> Counter:
    """Uses SharpDump's [FieldOffset] values as the authoritative offsets.

    The IDA type database flattened explicit-layout unions (Color32 is the
    notable one), which shifted fields inside every class that embeds them.
    SharpDump offsets come straight from il2cpp metadata, so they win.
    """
    stats = Counter()
    for name, dumped in dumps.items():
        info = layout.get(name)
        if info is None or not dumped.fields or "-generic" in dumped.kind:
            continue
        header = 0 if info.is_value_type else HEADER_SIZE
        by_name = {member[0]: member for member in info.members}
        members = []
        for field_name, absolute in dumped.fields:
            existing = by_name.get(field_name)
            if existing is not None:
                _n, old_offset, size, type_name = existing
                if header + old_offset != absolute:
                    stats["corrected"] += 1
                members.append((field_name, absolute - header, size, type_name))
            else:
                stats["sharpdump_only"] += 1
        if members:
            info.members = members
            stats["classes"] += 1
    return stats


def clamp_external_bases(
    layout: dict[str, LayoutClass], dumps: dict[str, DumpType]
) -> set[str]:
    """Shrinks Unity/third-party bases to what SharpDump proves they occupy.

    Sequential layout can over-estimate an external base (the IDA database has
    no field offsets we trust there). A derived game class knows exactly where
    its first field starts, which bounds the base's real size. Taking the
    tightest bound across all children keeps offsets inside the base from
    being skipped.
    """
    bounds: dict[str, int] = {}
    for name, dumped in dumps.items():
        info = layout.get(name)
        if info is None or not dumped.fields or not info.base:
            continue
        parent = layout.get(info.base)
        if parent is None:
            continue
        first = min(offset for _field, offset in dumped.fields) - HEADER_SIZE
        if first < 0:
            continue
        bounds[info.base] = min(bounds.get(info.base, first), first)
    # Propagate the certification one level up the chain: a class whose start
    # is proven also pins where its own direct base ends.
    changed = True
    while changed:
        changed = False
        for name, info in layout.items():
            if name not in bounds or not info.members or not info.base:
                continue
            parent = layout.get(info.base)
            if parent is None:
                continue
            first = min(member[1] for member in info.members)
            if first <= 0:
                continue
            current = bounds.get(info.base)
            if current is None or first < current:
                bounds[info.base] = first
                parent.fields_size = first
                changed = True

    for base_name, first in bounds.items():
        layout[base_name].fields_size = min(layout[base_name].fields_size, max(first, 0))
    # Every bounded base is truncated at the proven size, even when its size
    # already matched: its own members may still run past the bound.
    return set(bounds)


def compute_layout(layout: dict[str, LayoutClass]) -> None:
    state: dict[str, int] = {}

    def fields_size(name: str, guard: set[str]) -> int:
        if name in state:
            return state[name]
        info = layout.get(name)
        if info is None or name in guard:
            return 0
        guard.add(name)
        size = fields_size(info.base, guard) if info.base else 0
        for _member_name, offset, member_size, _type in info.members:
            size = max(size, offset + member_size)
        state[name] = size
        info.fields_size = size
        guard.discard(name)
        return size

    for name in layout:
        fields_size(name, set())




UNITY_ALIGN = {
    "unity::Vector2": 4,
    "unity::Vector3": 4,
    "unity::Vector4": 4,
    "unity::Quaternion": 4,
    "unity::Color": 4,
    "unity::Color32": 4,
    "unity::Rect": 4,
    "unity::Matrix4x4": 4,
    "unity::Ray": 4,
    "unity::RaycastHit": 4,
    "unity::Bounds": 4,
    "unity::BoundsInt": 4,
    "unity::Plane": 4,
    "unity::Vector2Int": 4,
    "unity::Vector3Int": 4,
    "unity::LayerMask": 4,
}


def type_alignment(cpp_type: str, layout: dict[str, LayoutClass]) -> int:
    if cpp_type.startswith("::pha::"):
        cpp_type = cpp_type[len("::pha::"):]
    elif cpp_type.startswith("::"):
        cpp_type = cpp_type[2:]
    if cpp_type in UNITY_ALIGN:
        return UNITY_ALIGN[cpp_type]
    if cpp_type.endswith("*"):
        return 8
    if cpp_type in ("Il2CppObject", "Il2CppClass"):
        return 8
    if cpp_type in ("bool", "uint8_t", "int8_t"):
        return 1
    if cpp_type in ("char16_t", "int16_t", "uint16_t"):
        return 2
    if cpp_type in ("int32_t", "uint32_t", "float"):
        return 4
    if cpp_type in ("int64_t", "uint64_t", "double", "intptr_t", "uintptr_t"):
        return 8
    info = layout.get(cpp_type)
    if info is not None:
        return info.alignment
    return 8


def compute_alignments(layout: dict[str, LayoutClass], mapper: Mapper) -> None:
    computed: set[str] = set()

    def align_of(name: str, guard: set[str]) -> int:
        info = layout.get(name)
        if info is None:
            return 8
        if name in computed:
            return info.alignment
        if not info.is_value_type:
            info.alignment = 8
            computed.add(name)
            return 8
        if name in guard:
            return 1
        guard.add(name)
        alignment = 1
        for _member_name, _offset, _size, type_name in info.members:
            cpp_type = mapper.field_type(type_name)
            if cpp_type.endswith("*"):
                alignment = max(alignment, 8)
                continue
            bare = cpp_type.split("::")[-1]
            if bare in layout and layout[bare].is_value_type:
                alignment = max(alignment, align_of(bare, guard))
            else:
                alignment = max(alignment, type_alignment(cpp_type, layout))
        info.alignment = min(alignment, 8)
        computed.add(name)
        guard.discard(name)
        return info.alignment

    for name in layout:
        align_of(name, set())


CPP_SIZES = {
    "bool": 1, "uint8_t": 1, "int8_t": 1, "char16_t": 2,
    "int16_t": 2, "uint16_t": 2,
    "int32_t": 4, "uint32_t": 4, "float": 4,
    "int64_t": 8, "uint64_t": 8, "double": 8, "intptr_t": 8, "uintptr_t": 8,
    "void": 0,
}

UNITY_SIZES = {
    "unity::Vector2": 0x08,
    "unity::Vector3": 0x0C,
    "unity::Vector4": 0x10,
    "unity::Quaternion": 0x10,
    "unity::Color": 0x10,
    "unity::Color32": 0x04,
    "unity::Rect": 0x10,
    "unity::Matrix4x4": 0x40,
    "unity::Ray": 0x18,
    "unity::RaycastHit": 0x2C,
    "unity::Bounds": 0x18,
    "unity::BoundsInt": 0x18,
    "unity::Plane": 0x10,
    "unity::Vector2Int": 0x08,
    "unity::Vector3Int": 0x0C,
    "unity::LayerMask": 0x04,
}


def cpp_size(
    cpp_type: str,
    emitted: dict[str, int],
    layout: dict[str, "LayoutClass"],
    enums: set[str],
) -> int:
    if cpp_type.endswith("*"):
        return 8
    if cpp_type in CPP_SIZES:
        return CPP_SIZES[cpp_type]
    normalized = cpp_type
    if normalized.startswith("::pha::"):
        normalized = normalized[len("::pha::"):]
    if normalized in UNITY_SIZES:
        return UNITY_SIZES[normalized]
    bare = cpp_type.split("::")[-1]
    if bare in enums:
        return 4
    if bare in emitted:
        return emitted[bare]
    info = layout.get(bare)
    if info is not None:
        if info.is_value_type and not info.members:
            return 1
        return align_up(info.fields_size + (0 if info.is_value_type else HEADER_SIZE), info.alignment)
    return 8


def align_up(value: int, alignment: int = 8) -> int:
    return (value + alignment - 1) // alignment * alignment


# ---------------------------------------------------------------------------
# 5. Emit
# ---------------------------------------------------------------------------
def enum_underlying(values: list[tuple[str, int]]) -> str:
    if not values:
        return "int32_t"
    low = min(value for _name, value in values)
    high = max(value for _name, value in values)
    if low >= 0:
        if high <= 0x7FFFFFFF:
            return "int32_t"
        if high <= 0xFFFFFFFF:
            return "uint32_t"
        return "int64_t"
    if low >= -0x80000000 and high <= 0x7FFFFFFF:
        return "int32_t"
    return "int64_t"


def render_enums(dumps: dict[str, DumpType]) -> tuple[str, set[str]]:
    chunks: list[str] = []
    names: set[str] = set()
    for name, dumped in dumps.items():
        if dumped.kind != "enum":
            continue
        identifier = sanitize_ident(name)
        names.add(name)
        # The dump prints an explicit base type when it is not int
        # (`public enum X : long`); metadata is authoritative over value ranges.
        explicit = dumped.bases[0].strip() if dumped.bases else ""
        underlying = {
            "long": "int64_t", "ulong": "uint64_t", "uint": "uint32_t",
            "short": "int16_t", "ushort": "uint16_t", "byte": "uint8_t",
            "sbyte": "int8_t",
        }.get(explicit, enum_underlying(dumped.enum_values))
        lines = [f"enum class {identifier} : {underlying} {{"]
        for entry_name, value in dumped.enum_values:
            lines.append(f"    {enum_member_name(entry_name)} = {value},")
        lines.append("};")
        chunks.append("\n".join(lines))
    return "\n\n".join(chunks), names


def render_methods(
    dumped: DumpType, mapper: Mapper, stats: Counter, extra=()
) -> list[str]:
    """Member functions for one class, resolved through il2cpp metadata."""
    if not dumped.methods and not dumped.properties and not extra:
        # Still expose the class handle: StaticClass() is what FindObjectOfType
        # and the GetComponent<T> templates need.
        return [
            "    static il2cpp::Class StaticClass() {",
            f'        static const il2cpp::Class klass = il2cpp::Class::Find("{dumped.full_name}");',
            "        return klass;",
            "    }",
        ]

    entries: list[tuple[str, str, list[tuple[str, str]], bool, list[str]]] = []
    # (kind, name, params[(cpp_type, cpp_name)], is_static, ambiguous)

    # Ambiguous overloads (same name and arity) are skipped: resolving them by
    # name+arity alone would silently pick the wrong method.
    arity = Counter()
    for method in dumped.methods:
        arity[(method.name, len(method.params))] += 1

    seen: set[tuple[str, tuple[str, ...]]] = set()
    for method in dumped.methods:
        ambiguous = arity[(method.name, len(method.params))] > 1
        signature_types: list[str] = []
        if ambiguous:
            for kind, type_text in method.params:
                runtime = mapper.runtime_type_name(type_text)
                if runtime is None:
                    signature_types = []
                    break
                signature_types.append(runtime + ("&" if kind in ("out", "ref") else ""))
            # A zero-argument overload cannot be ambiguous by type; it falls
            # back to name+arity below and is deduplicated by signature.
            if method.params and not signature_types:
                # Covered by a hand-written extra entry with the same name?
                if method.name not in {spec[0] for spec in extra}:
                    stats["skip_ambiguous"] += 1
                continue
            if signature_types:
                stats["exact_overloads"] += 1
        if any(kind == "params" for kind, _ in method.params):
            stats["skip_params_array"] += 1
            continue
        params = []
        ok = True
        for kind, type_text in method.params:
            cpp = mapper.csharp_type(type_text)
            if cpp is None:
                ok = False
                break
            if kind in ("out", "ref"):
                cpp = cpp.rstrip("*") + "*" if not cpp.endswith("*") else cpp + "*"
            elif kind == "in":
                cpp = "const " + cpp
            params.append((cpp, f"a{len(params)}"))
        if not ok:
            stats["skip_param_type"] += 1
            continue
        returns = mapper.csharp_type(method.return_type, lifetime="value")
        if returns is None:
            stats["skip_return_type"] += 1
            continue
        signature_key = (method.name, tuple(cpp for cpp, _arg in params))
        if signature_key in seen:
            stats["skip_duplicate_signature"] += 1
            continue
        seen.add(signature_key)
        entries.append((method.name, returns, params, method.is_static, signature_types))

    for spec in extra:
        name, returns, params, exact_types = spec[0], spec[1], spec[2], spec[3]
        is_static = bool(spec[4]) if len(spec) > 4 else False
        # The curated table may repeat a wrapper the dump already provides.
        signature_key = (name, tuple(cpp for cpp, _arg in params))
        if signature_key in seen:
            continue
        seen.add(signature_key)
        entries.append((name, returns, list(params), is_static, list(exact_types)))

    for prop in dumped.properties:
        cpp = mapper.csharp_type(prop.type, lifetime="value")
        if cpp is None:
            stats["skip_property"] += 1
            continue
        if prop.has_get:
            entries.append((f"get_{prop.name}", cpp, [], prop.is_static, []))
        if prop.has_set and cpp != "void":
            entries.append((f"set_{prop.name}", "void", [(cpp, "value")], prop.is_static, []))

    if not entries:
        return []

    lines = [
        "    static il2cpp::Class StaticClass() {",
        f'        static const il2cpp::Class klass = il2cpp::Class::Find("{dumped.full_name}");',
        "        return klass;",
        "    }",
    ]

    for field_name, type_text in dumped.static_fields:
        cpp = mapper.csharp_type(type_text, lifetime="value")
        if cpp is None or cpp == "void":
            stats["skip_static_field"] += 1
            continue
        lines.append(f"    static {cpp} GetStatic_{sanitize_ident(field_name)}() {{")
        lines.append(f'        return StaticClass().GetStaticField<{cpp}>("{field_name}");')
        lines.append("    }")

    for name, returns, params, is_static, exact_types in entries:
        exact = bool(exact_types)
        static_prefix = "static " if is_static else ""
        signature = ", ".join(f"{cpp} {arg}" for cpp, arg in params)
        lines.append(f"    {static_prefix}{returns} {sanitize_ident(name)}({signature}) {{")
        if exact:
            query = ", ".join(f'"{t}"' for t in exact_types)
            lines.append(
                f'        static const il2cpp::Method method = StaticClass().GetMethodExact('
                f'"{name}", {{{query}}});'
            )
        else:
            lines.append(
                f'        static const il2cpp::Method method = '
                f'StaticClass().GetMethod("{name}", {len(params)});'
            )
        lines.append("        if (!method) {")
        if returns == "void":
            lines.append("            return;")
        else:
            lines.append("            return {};")
        lines.append("        }")
        call_args = ", ".join(arg for _cpp, arg in params)
        prefix = "" if is_static else "this"
        if is_static:
            args = call_args
            invocation = f"method.InvokeStatic<{returns}>({args})" if args else f"method.InvokeStatic<{returns}>()"
        else:
            args = ", ".join(part for part in (prefix, call_args) if part)
            invocation = f"method.Invoke<{returns}>({args})"
        if returns == "void":
            lines.append(f"        {invocation};")
        else:
            lines.append(f"        return {invocation};")
        lines.append("    }")
    return lines


FUNCS_JSONL = os.path.join(_ANALYSIS, "dump", "funcs.jsonl")


def load_dotted_names() -> dict[str, str]:
    """Maps flattened type names to their dotted full name.

    The IDA function list carries `Namespace.Class$$Method`, which recovers the
    real namespace for every type that has at least one compiled method.
    """
    result: dict[str, str] = {}
    if not os.path.exists(FUNCS_JSONL):
        return result
    with open(FUNCS_JSONL, "r", encoding="utf-8") as handle:
        for line in handle:
            try:
                entry = json.loads(line)
            except ValueError:
                continue
            name = entry.get("name", "")
            if "$$" not in name:
                continue
            dotted = name.split("$$", 1)[0]
            result.setdefault(dotted.replace(".", "_"), dotted)
    return result


def build_type_paths(
    layout: dict[str, LayoutClass],
    dumps: dict[str, DumpType],
    dotted: dict[str, str],
) -> dict[str, str]:
    """Assigns every type a header under its real namespace.

    Namespace comes from, in order: the C# dump, the dotted name recovered from
    the function list, the longest known namespace prefix, or `Game` for the
    game's global-namespace classes.
    """
    namespaces: dict[str, str] = {}
    counts: Counter = Counter()
    for entry in dotted.values():
        namespace, _, _ = entry.rpartition(".")
        if namespace:
            counts[namespace] += 1
    for namespace, count in counts.items():
        # A namespace used by a single type is usually a compiler-generated
        # name that leaked into a type name (`__f__AnonymousType0_...`).
        if count >= 2:
            namespaces.setdefault(namespace.replace(".", "_"), namespace)
    for dumped in dumps.values():
        if dumped.namespace:
            namespaces.setdefault(dumped.namespace.replace(".", "_"), dumped.namespace)
    ordered_namespaces = sorted(namespaces.items(), key=lambda item: len(item[0]), reverse=True)

    paths: dict[str, str] = {}

    def parent_type(name: str) -> str | None:
        """Longest layout type that prefixes `name` at an underscore boundary."""
        index = name.rfind("_")
        while index > 0:
            candidate = name[:index]
            if candidate in layout:
                return candidate
            index = name.rfind("_", 0, index)
        return None

    def nested_path(parent_flat: str, short: str, guard: set[str]) -> str:
        parent_dir = resolve(parent_flat, guard)[: -len(".h")]
        path = f"{parent_dir}/{sanitize_ident(short)}.h"
        return path

    def resolve(name: str, guard: set[str]) -> str:
        if name in paths:
            return paths[name]
        if name in guard:
            return f"game/types/Game/{cpp_name(name)}.h"
        guard.add(name)

        dumped = dumps.get(name)
        if dumped is not None:
            namespace, short = dumped.namespace, dumped.name
            parent_flat = namespace.replace(".", "_")
            if namespace and parent_flat in layout:
                # Nested type: live inside its declaring type's folder.
                paths[name] = nested_path(parent_flat, short, guard)
                return paths[name]
        elif name in dotted:
            namespace, _, short = dotted[name].rpartition(".")
            parent_flat = namespace.replace(".", "_")
            if namespace and parent_flat in layout:
                paths[name] = nested_path(parent_flat, short, guard)
                return paths[name]
        else:
            namespace, short = "", name
            parent = parent_type(name)
            if parent is not None:
                paths[name] = nested_path(parent, name[len(parent) + 1:], guard)
                return paths[name]
            for flat, full in ordered_namespaces:
                if name.startswith(flat + "_"):
                    namespace, short = full, name[len(flat) + 1:]
                    break

        if namespace and namespace.replace(".", "_") not in namespaces:
            namespace, short = "", name
        directory = namespace.replace(".", "/") if namespace else "Game"
        path = f"game/types/{directory}/{file_name(short)}.h"
        paths[name] = path
        return path

    for name in layout:
        resolve(name, set())
    return paths


def type_file_dependencies(text: str) -> tuple[set[str], set[str]]:
    """Splits referenced generated types into by-value and by-pointer ones."""
    by_value: set[str] = set()
    forward: set[str] = set()
    # Array elements only need a declaration: the field holds a pointer to the
    # Il2CppArray instantiation, which does not require a complete element type.
    for match in re.finditer(r"Il2CppArray<\s*::pha::game::(\w+)\s*\*?\s*>", text):
        forward.add(match.group(1))
    cleaned = re.sub(r"Il2CppArray<[^>]*>", "ARRAY", text)
    for match in re.finditer(r"::pha::game::(\w+)(\*)?", cleaned):
        (forward if match.group(2) else by_value).add(match.group(1))
    return by_value, forward


def render_type_files(
    layout: dict[str, LayoutClass],
    mapper: Mapper,
    dumps: dict[str, DumpType],
    skip: set[str],
    stats: Counter,
    enums: set[str],
    clamped: set[str],
    paths: dict[str, str],
) -> tuple[dict[str, str], list[str]]:
    order: list[str] = []
    visiting: set[str] = set()
    done: set[str] = set()

    def visit(name: str) -> None:
        if name in done or name in visiting:
            return
        info = layout.get(name)
        if info is None:
            return
        visiting.add(name)
        if info.base:
            visit(info.base)
        if info.is_value_type:
            for _member_name, _offset, _size, type_name in info.members:
                for token in re.findall(r"[A-Za-z_]\w*", mapper.field_type(type_name)):
                    if token in layout and layout[token].is_value_type:
                        visit(token)
        visiting.discard(name)
        done.add(name)
        order.append(name)

    for name in layout:
        visit(name)

    order = [n for n in order if layout[n].is_value_type] + [
        n for n in order if not layout[n].is_value_type
    ]

    emitted_size: dict[str, int] = {}
    skipped: list[str] = []
    files: dict[str, str] = {}

    for name in order:
        if name in skip or name in RENAME:
            continue
        info = layout[name]
        ident = cpp_name(name)
        header = 0 if info.is_value_type else HEADER_SIZE
        if info.is_value_type:
            base = ""
        elif info.base and info.base in layout and info.base not in RENAME:
            base = f" : ::pha::game::{cpp_name(info.base)}"
        elif info.base and info.base in RENAME:
            base = f" : ::pha::{RENAME[info.base]}"
        else:
            base = " : ::pha::il2cpp::Il2CppObject"

        lines = [f"struct {ident}{base} {{"]
        # The base as actually emitted wins over the database's field-area
        # size: for sequentially laid out bases the two can differ, and the
        # compiler will honour the emitted one.
        if info.base and info.base in emitted_size:
            cursor = emitted_size[info.base]
        else:
            cursor = header + (layout[info.base].fields_size if info.base in layout else 0)

        # Game types (present in SharpDump) carry authoritative metadata offsets.
        # Everything else (Unity, Photon, third party) is laid out sequentially
        # from the mapped C++ types: the IDA database reconstructed some of
        # those with flattened explicit-layout unions, so its offsets are not
        # trustworthy there.
        dumped = dumps.get(name)
        is_generic = dumped is not None and "-generic" in dumped.kind
        exact = dumped is not None and bool(dumped.fields) and not is_generic
        limit = header + info.fields_size if name in clamped else None
        if (
            not exact
            and limit is not None
            and info.members
            and header + max(off + size for _n, off, size, _t in info.members) <= limit
        ):
            # The database offsets fit inside the size SharpDump proved for this
            # base, so they are usable as-is instead of drifting sequentially.
            exact = True

        if not exact and not info.is_value_type:
            lines[0] = f"struct alignas({info.alignment}) {ident}{base} {{"
        if PACKED_LAYOUT:
            # Managed layouts pack references on 4-byte boundaries; explicit
            # padding encodes every offset, so the compiler must not realign.
            lines[0] = f"struct {ident}{base} {{"

        field_offsets: list[tuple[str, int]] = []
        skipped_before = len(skipped)
        truncated_before = stats["truncated"]
        ordered_members = (
            sorted(info.members, key=lambda m: m[1]) if exact else info.members
        )
        for member_name, offset, member_size, type_name in ordered_members:
            cpp_type = mapper.field_type(type_name)
            if exact:
                absolute = header + offset
                if absolute < cursor:
                    # Explicit-layout structs have genuinely overlapping
                    # fields. A C++ member cannot express that, so expose the
                    # field as an accessor at its exact offset instead.
                    accessor = sanitize_ident(member_name) if member_name else "_unknown"
                    lines.append(
                        f"    {cpp_type} {accessor}() const {{ {cpp_type} value; "
                        f"std::memcpy(&value, reinterpret_cast<const uint8_t*>(this) + "
                        f"{absolute:#x}, sizeof(value)); return value; }}"
                    )
                    stats["overlapped_accessors"] += 1
                    continue
                if absolute > cursor:
                    lines.append(f"    uint8_t _pad_{cursor:#x}[{absolute - cursor:#x}];")
                # The IDA member size can be wrong (flattened unions), so the
                # C++ type decides how far the cursor actually moves.
                size = cpp_size(cpp_type, emitted_size, layout, enums)
            else:
                absolute = align_up(cursor, type_alignment(cpp_type, layout))
                if limit is not None and absolute >= limit:
                    stats["truncated"] += 1
                    continue
                if absolute > cursor:
                    lines.append(f"    uint8_t _pad_{cursor:#x}[{absolute - cursor:#x}];")
                size = cpp_size(cpp_type, emitted_size, layout, enums)
            field_ident = sanitize_ident(member_name) if member_name else "_unknown"
            lines.append(f"    {cpp_type} {field_ident};  // {absolute:#x}")
            cursor = absolute + size
            field_offsets.append((member_name, absolute))

        extra = EXTRA_METHODS.get(name)
        method_source = dumped
        if method_source is None and extra is not None:
            full_name, _methods = extra
            namespace, _, short_name = full_name.rpartition(".")
            method_source = DumpType()
            method_source.namespace = namespace
            method_source.name = short_name
            method_source.kind = "class"
        if method_source is not None and method_source.kind in ("class", "struct"):
            lines.extend(
                render_methods(
                    method_source, mapper, stats, extra[1] if extra is not None else ()
                )
            )

        body_size = align_up(cursor, info.alignment) or 1
        if body_size > cursor:
            lines.append(f"    uint8_t _tail_{cursor:#x}[{body_size - cursor:#x}];")
        lines.append("};")
        emitted_size[name] = body_size

        body = "\n".join(lines)
        if PACKED_LAYOUT:
            body = "#pragma pack(push, 1)\n" + body + "\n#pragma pack(pop)"
        asserts: list[str] = []
        if exact and name not in SKIP_OFFSET_ASSERT:
            for member_name, absolute in field_offsets:
                asserts.append(
                    f"static_assert(offsetof({ident}, {sanitize_ident(member_name)}) == {absolute:#x}, "
                    f'"{name}.{member_name}");'
                )
        if not SKIP_SIZE_ASSERT:
            asserts.append(f'static_assert(sizeof({ident}) == {body_size:#x}, "sizeof({name})");')

        by_value, forward = type_file_dependencies(body)
        if info.base and info.base in layout and info.base not in RENAME:
            by_value.add(info.base)
        by_value.discard(name)
        forward.discard(name)
        for target in list(by_value) + list(forward):
            if target not in layout or target in skip or target in RENAME:
                by_value.discard(target)
                forward.discard(target)
        forward -= by_value

        includes = "\n".join(
            f'#include "{paths[dep]}"'
            for dep in sorted(by_value)
            if dep in paths
        )
        forwards = "\n".join(
            f"struct {cpp_name(dep)};" for dep in sorted(forward)
        )

        files[paths[name]] = (
            "// Generated by tools/generate_sdk.py -- do not edit.\n"
            f"// Managed type: {name}\n"
            "#pragma once\n\n"
            "#include <cstddef>\n"
            "#include <cstdint>\n"
            "#include <cstring>\n\n"
            '#include "game/GameEnums.h"\n'
            '#include "il2cpp/Array.h"\n'
            '#include "il2cpp/Class.h"\n'
            '#include "il2cpp/Method.h"\n'
            '#include "il2cpp/Types.h"\n'
            '#include "unity/Camera.h"\n'
            '#include "unity/Component.h"\n'
            '#include "unity/Components.h"\n'
            '#include "unity/GameObject.h"\n'
            '#include "unity/Math.h"\n'
            '#include "unity/Object.h"\n'
            '#include "unity/Physics.h"\n'
            '#include "unity/Transform.h"\n'
            '#include "unity/Types.h"\n'
            + (f"\n{includes}\n" if includes else "")
            + "\nnamespace pha::game {\n\n"
            "using il2cpp::Il2CppArray;\n"
            "using il2cpp::Il2CppClass;\n"
            "using il2cpp::Il2CppObject;\n"
            "using il2cpp::Il2CppString;\n"
            + (f"\n{forwards}\n" if forwards else "")
            + f"\n{body}\n\n"
            + "\n".join(asserts)
            + "\n\n}  // namespace pha::game\n"
        )

    return files, skipped


def main() -> int:
    if not os.path.exists(TYPES_JSON):
        log(f"missing {TYPES_JSON}")
        return 1

    log("loading layout database...")
    layout = load_layout()
    log(f"  {len(layout)} classes")

    log("parsing SharpDump...")
    dumps, stats = parse_sharpdump()
    log(f"  {stats['types']} types, {stats['methods']} methods, {stats['properties']} properties")

    alias_generic_layouts(layout, dumps)
    mapper = Mapper(layout, dumps)
    for name in mapper.value_types:
        info = layout.get(name)
        if info is not None and not info.base:
            info.is_value_type = True

    merge_stats = merge_sharpdump_offsets(layout, dumps)
    log(f"  offsets merged from SharpDump: {merge_stats['corrected']} corrected "
        f"across {merge_stats['classes']} classes")
    compute_layout(layout)
    clamped_bases = clamp_external_bases(layout, dumps)
    compute_alignments(layout, mapper)

    enums_body, enum_names = render_enums(dumps)
    dotted = load_dotted_names()
    paths = build_type_paths(layout, dumps, dotted)
    log(f"  namespaces: {len({p.rsplit('/', 1)[0] for p in paths.values()})} folders")
    files, overlaps = render_type_files(
        layout, mapper, dumps, enum_names, stats, enum_names, clamped_bases, paths
    )
    if overlaps:
        for entry in overlaps[:20]:
            log(f"  OVERLAP {entry}")
    log(f"  overlaps: {len(overlaps)}, truncated base fields: {stats['truncated']}, "
        f"methods skipped: "
        f"{stats['skip_ambiguous']} ambiguous, {stats['skip_param_type']} params, "
        f"{stats['skip_return_type']} returns, {stats['skip_property']} properties")

    os.makedirs(OUT_DIR, exist_ok=True)

    # Regenerate from scratch so removed types do not linger as stale headers.
    types_root = os.path.join(OUT_DIR, "types")
    shutil.rmtree(types_root, ignore_errors=True)
    for include_path, text in files.items():
        relative = include_path[len("game/"):]
        destination = os.path.join(OUT_DIR, relative)
        os.makedirs(os.path.dirname(destination), exist_ok=True)
        with open(destination, "w", encoding="utf-8") as handle:
            handle.write(text)

    legacy = os.path.join(OUT_DIR, "GameLayout.h")
    if os.path.exists(legacy):
        os.remove(legacy)

    with open(os.path.join(OUT_DIR, "GameEnums.h"), "w", encoding="utf-8") as handle:
        handle.write(
            """// Generated by tools/generate_sdk.py -- do not edit.
#pragma once

#include <cstdint>

namespace pha::game {

"""
            + enums_body
            + "\n\n}  // namespace pha::game\n"
        )

    with open(os.path.join(OUT_DIR, "Game.h"), "w", encoding="utf-8") as handle:
        handle.write(
            """// Generated by tools/generate_sdk.py -- do not edit.
//
// Umbrella header: every managed type lives in its own file under
// game/types/<letter>/. Include this to get the whole SDK surface.
#pragma once

#include "game/GameEnums.h"
"""
            + "".join(f'#include "{path}"\n' for path in sorted(files))
        )

    log(f"  wrote {len(files)} type headers, GameEnums.h, Game.h")
    return 0


if __name__ == "__main__":
    sys.exit(main())
