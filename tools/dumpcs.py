#!/usr/bin/env python3
"""Parser for Il2CppDumper's `dump.cs`.

The format is a single file with `// Namespace:` comments above each type,
fields annotated with `// 0xNN` offsets and methods annotated with `// RVA:`
comments. Types may be nested; obfuscated identifiers are common.
"""

from __future__ import annotations

import re
from dataclasses import dataclass, field

NAMESPACE_RE = re.compile(r"^// Namespace:\s?(.*?)\s*$")
TYPE_RE = re.compile(
    r"^(?:public|internal|private|protected|sealed|abstract|static|readonly|partial|new|\s)*"
    r"(?P<kind>class|struct|enum|interface)\s+"
    r"(?P<name>[^\s:<]+)\s*"
    r"(?P<generic><[^>]*>)?\s*"
    r"(?::\s*(?P<bases>[^{]+?))?\s*"
    r"(?://.*)?$"
)
FIELD_RE = re.compile(
    r"^\s*(?P<mods>(?:(?:public|internal|private|protected|static|readonly|const|volatile|new)\s+)*)"
    r"(?P<type>[A-Za-z_\u0080-\uffff][\w\.\<\>\[\],\?\u0080-\uffff ]*?)\s+"
    r"(?P<name>[^\s;=]+)\s*;"
    r"(?:\s*//\s*(?P<offset>0x[0-9A-Fa-f]+))?"
)
METHOD_RE = re.compile(
    r"^\s*(?P<mods>(?:(?:public|internal|private|protected|static|readonly|unsafe|extern|new|virtual|override|abstract|sealed|partial)\s+)*)"
    r"(?P<ret>[A-Za-z_\u0080-\uffff][\w\.\<\>\[\],\?\u0080-\uffff ]*?)\s+"
    r"(?P<name>[^\s(]+)\s*\((?P<params>[^)]*)\)"
)
ENUM_VALUE_RE = re.compile(
    r"^\s*public\s+const\s+[^\s]+\s+(?P<name>[^\s=]+)\s*=\s*(?P<value>-?\d+)\s*;"
)
RVA_RE = re.compile(r"^// RVA: 0x[0-9A-Fa-f]+")
SLOT_RE = re.compile(r"Slot: (\d+)")


def is_obfuscated(name: str) -> bool:
    return any(ord(char) > 0x7F for char in name)


@dataclass
class Field:
    name: str
    type: str
    offset: int | None
    is_static: bool
    formerly_serialized_as: str | None = None


@dataclass
class Method:
    name: str
    return_type: str
    params: list[str]
    is_static: bool
    slot: int | None = None


@dataclass
class DumpType:
    namespace: str
    name: str
    kind: str
    bases: list[str] = field(default_factory=list)
    fields: list[Field] = field(default_factory=list)
    methods: list[Method] = field(default_factory=list)
    enum_values: list[tuple[str, int]] = field(default_factory=list)

    @property
    def parent(self) -> str | None:
        # Nested types are declared with a dotted name: "GhostAI.States".
        return self.name.rsplit(".", 1)[0] if "." in self.name else None

    @property
    def short_name(self) -> str:
        return self.name.rsplit(".", 1)[-1]

    @property
    def full_name(self) -> str:
        prefix = f"{self.namespace}." if self.namespace else ""
        return f"{prefix}{self.name}"

    @property
    def flat_name(self) -> str:
        return self.full_name.replace(".", "_")


def split_params(text: str) -> list[str]:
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
        part = re.sub(r"^(?:out|ref|in|params)\s+", "", part)
        # Drop attributes and default values.
        part = part.split("=")[0].strip()
        part = re.sub(r"\[[^\]]*\]", "", part).strip()
        match = re.match(r"^(?P<type>.+?)\s+[^\s]+$", part)
        result.append(match.group("type").strip() if match else part)
    return result


def parse(path: str) -> dict[str, DumpType]:
    types: dict[str, DumpType] = {}
    namespace = ""
    scope: list[tuple[str, int]] = []  # (flat type name, body depth)
    depth = 0
    pending_rva = False
    pending_slot = None
    pending_formerly = None

    with open(path, "r", encoding="utf-8", errors="replace") as handle:
        for raw in handle:
            line = raw.rstrip("\n")
            stripped = line.strip()

            ns_match = NAMESPACE_RE.match(stripped)
            if ns_match:
                namespace = ns_match.group(1)
                continue

            if stripped.startswith("// RVA:"):
                pending_rva = True
                slot_match = SLOT_RE.search(stripped)
                pending_slot = int(slot_match.group(1)) if slot_match else None
                continue
            formerly = re.match(r'^\[FormerlySerializedAs\("([^"]+)"\)\]', stripped)
            if formerly:
                pending_formerly = formerly.group(1)
                continue
            if not stripped or stripped.startswith("//") or stripped.startswith("["):
                continue

            opens = line.count("{")
            closes = line.count("}")
            current = types.get(scope[-1][0]) if scope else None

            type_match = TYPE_RE.match(line) if not stripped.endswith(";") else None
            if type_match:
                name = type_match.group("name")
                dumped = DumpType(
                    namespace=namespace,
                    # Keep generic arguments so `Expression` and
                    # `Expression<TDelegate>` do not collapse onto one key.
                    name=name + (type_match.group("generic") or ""),
                    kind=type_match.group("kind"),
                )
                bases = type_match.group("bases")
                if bases:
                    dumped.bases = [b.strip() for b in bases.split(",") if b.strip()]
                if type_match.group("generic"):
                    dumped.kind += "-generic"
                types[dumped.flat_name] = dumped
                scope.append((dumped.flat_name, depth + 1))
            elif current is not None:
                if current.kind.startswith("enum"):
                    enum_match = ENUM_VALUE_RE.match(line)
                    if enum_match:
                        current.enum_values.append(
                            (enum_match.group("name"), int(enum_match.group("value")))
                        )
                elif pending_rva:
                    method_match = METHOD_RE.match(line)
                    if method_match:
                        current.methods.append(
                            Method(
                                name=method_match.group("name"),
                                return_type=method_match.group("ret").strip(),
                                params=split_params(method_match.group("params")),
                                is_static="static" in method_match.group("mods"),
                                slot=pending_slot,
                            )
                        )
                    pending_rva = False
                    pending_slot = None
                else:
                    field_match = FIELD_RE.match(line)
                    if field_match and field_match.group("offset"):
                        current.fields.append(
                            Field(
                                name=field_match.group("name"),
                                type=field_match.group("type").strip(),
                                offset=int(field_match.group("offset"), 16),
                                is_static="static" in field_match.group("mods"),
                                formerly_serialized_as=pending_formerly,
                            )
                        )
                    pending_formerly = None

            depth += opens - closes
            if closes and scope and depth < scope[-1][1]:
                while scope and depth < scope[-1][1]:
                    scope.pop()
    return types


if __name__ == "__main__":
    import sys

    parsed = parse(sys.argv[1])
    print(f"types: {len(parsed)}")
    fields = sum(len(t.fields) for t in parsed.values())
    methods = sum(len(t.methods) for t in parsed.values())
    print(f"fields: {fields}, methods: {methods}")
    obf = sum(1 for t in parsed.values() if is_obfuscated(t.name))
    print(f"obfuscated type names: {obf}")
