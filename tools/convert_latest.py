#!/usr/bin/env python3
"""Converts the latest Il2CppDumper dump into the generator's input format.

A fresh build only ships `dump.cs`, while the generator expects an IDA-style
`types.json` plus a C# source tree. This script rewrites `dump.cs` into both,
using the names recovered by `tools/deobfuscate.py`:

    .latest_dumps/model/types.json
    .latest_dumps/model/sharpdump/Assembly-CSharp/<Namespace>/<Type>.cs

Nested types are flattened as `Parent_Nested` (the generator flattens names the
same way). Members whose names could not be recovered become `field_0xNN`;
methods without a recovered name are dropped rather than guessed.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import sys
from collections import defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import dumpcs  # noqa: E402
import deobfuscate as deob  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

PRIMITIVE_SIZES = {
    "Boolean": 1, "Byte": 1, "SByte": 1, "Char": 2,
    "Int16": 2, "UInt16": 2, "Int32": 4, "UInt32": 4, "Single": 4,
    "Int64": 8, "UInt64": 8, "Double": 8, "IntPtr": 8, "UIntPtr": 8,
}

ALIASES = {
    "bool": "Boolean", "byte": "Byte", "sbyte": "SByte", "char": "Char",
    "short": "Int16", "ushort": "UInt16", "int": "Int32", "uint": "UInt32",
    "long": "Int64", "ulong": "UInt64", "float": "Single", "double": "Double",
    "string": "String", "object": "Object", "void": "Void",
}


MAX_NAME = 90


def shorten(name: str) -> str:
    if len(name) <= MAX_NAME:
        return name
    import hashlib

    digest = hashlib.sha1(name.encode("utf-8", "replace")).hexdigest()[:8]
    return f"{name[:MAX_NAME - 9]}_{digest}"


def sanitize(name: str) -> str:
    if all(ord(char) < 0x80 for char in name):
        return name
    return "u_" + "".join(
        char if (char.isalnum() and ord(char) < 0x80) else f"_{ord(char):x}_" for char in name
    )


class Naming:
    """Maps every type in the new dump to an emitted source name."""

    def __init__(self, new: dict[str, dumpcs.DumpType], matcher: deob.Matcher) -> None:
        self.new = new
        self.matcher = matcher
        self.names: dict[str, str] = {}  # flat -> emitted name (no namespace)
        self.dotted: dict[str, str] = {}  # flat -> emitted full name
        self._resolve_all()
        # Replacements for type mentions inside field/method signatures.
        self.renames: list[tuple[str, str]] = []
        for flat, dumped in new.items():
            emitted = self.dotted[flat]
            # Only replace fully qualified mentions: replacing a bare short name
            # would mangle unrelated types (Vector3 inside System.Numerics).
            if dumped.full_name and dumped.full_name != emitted:
                self.renames.append((dumped.full_name, emitted))
        self.renames.sort(key=lambda item: len(item[0]), reverse=True)

    def _resolve_all(self) -> None:
        def resolve(flat: str, guard: set[str]) -> str:
            if flat in self.dotted:
                return self.dotted[flat]
            dumped = self.new.get(flat)
            if dumped is None:
                return flat
            old_flat = self.matcher.new_to_old.get(flat)
            if old_flat is not None:
                old_type = self.matcher.old[old_flat]
                # Layout-only reference types have no dotted name; fall back to
                # the name as written in the new dump.
                if "." in old_type.dotted:
                    short = old_type.dotted.rsplit(".", 1)[-1]
                else:
                    short = sanitize(dumped.short_name)
                if dumped.parent:
                    parent_flat = self._parent_flat(dumped)
                    parent_old = self.matcher.new_to_old.get(parent_flat)
                    if parent_old and old_flat.startswith(parent_old + "_"):
                        short = old_flat[len(parent_old) + 1:]
            else:
                short = sanitize(dumped.short_name)
            if dumped.parent and flat not in guard:
                guard.add(flat)
                parent_flat = self._parent_flat(dumped)
                if parent_flat in self.new:
                    parent_name = resolve(parent_flat, guard)
                else:
                    # The dump writes the full nesting chain in `name`; only the
                    # last segment needs replacing.
                    parent_name = dumped.name.rsplit(".", 1)[0]
                name = f"{parent_name}.{short}"
                self.names[flat] = name
                self.dotted[flat] = name
                return name
            self.names[flat] = short
            prefix = f"{dumped.namespace}." if dumped.namespace else ""
            self.dotted[flat] = prefix + short
            return short

        for flat in self.new:
            resolve(flat, set())

    def _parent_flat(self, dumped: dumpcs.DumpType) -> str:
        parent = dumped.parent or ""
        base = f"{dumped.namespace}.{parent}" if dumped.namespace else parent
        return base.replace(".", "_")

    def field_type(self, text: str) -> str:
        """Rewrites a field type, mapping unresolvable names to a 4-byte int.

        Types missing from the dump are almost always enums from another
        assembly; treating them as `int32_t` keeps the managed layout intact
        instead of inserting an 8-byte pointer.
        """
        rewritten = self.rewrite(text)
        stripped = rewritten.strip().rstrip("&")
        if stripped.endswith("[]") or "<" in stripped:
            return rewritten
        short = stripped.split(".")[-1]
        if short in ALIASES or short in PRIMITIVE_SIZES or short in ("String", "Object"):
            return rewritten
        flat = rewritten.replace(".", "_")
        if flat in self.new:
            return rewritten
        if any(t.short_name == short for t in self.new.values()):
            return rewritten
        return "int32_t"

    def resolve_base(self, dumped: dumpcs.DumpType, base: str) -> str:
        """Resolves a base class name written relative to the declaring type."""
        candidates = [base]
        if dumped.namespace:
            candidates.append(f"{dumped.namespace}.{base}")
        candidates.append(self.rewrite(base))
        own_flat = dumped.flat_name
        for candidate in candidates:
            flat = candidate.replace(".", "_")
            target = self.new.get(flat)
            if (
                target is not None
                and flat != own_flat
                and target.kind.startswith(("class", "struct"))
                and self.dotted.get(flat) != self.dotted.get(own_flat)
            ):
                return self.dotted[flat]
        # Unique short-name match across the whole dump.
        short = base.split(".")[-1]
        matches = [
            flat for flat, t in self.new.items()
            if t.short_name == short and flat != own_flat
            and t.kind.startswith(("class", "struct"))
        ]
        if len(matches) == 1:
            return self.dotted[matches[0]]
        return self.rewrite(base)

    def rewrite(self, text: str) -> str:
        for old, new in self.renames:
            if old in text:
                text = text.replace(old, new)
        return text


def type_size(text: str, kinds: dict[str, dumpcs.DumpType], memo: dict[str, int]) -> int:
    text = text.strip().rstrip("&")
    if text.endswith("[]") or "<" in text:
        return 8
    short = text.split(".")[-1]
    name = ALIASES.get(short, short)
    if name in PRIMITIVE_SIZES:
        return PRIMITIVE_SIZES[name]
    if name in ("String", "Object"):
        return 8
    dumped = kinds.get(text) or kinds.get(short)
    if dumped is None:
        return 8
    if dumped.kind.startswith("enum"):
        return 4
    if dumped.kind.startswith("struct"):
        if text in memo:
            return memo[text]
        size = 0
        for field in dumped.fields:
            if not field.is_static:
                size = max(size, field.offset + type_size(field.type, kinds, memo))
        memo[text] = size or 1
        return memo[text]
    return 8


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--dump", default=os.path.join(ROOT, ".latest_dumps", "dump", "dump.cs"))
    parser.add_argument("--out", default=os.path.join(ROOT, ".latest_dumps", "model"))
    args = parser.parse_args()

    print("loading reference and dump...")
    old = deob.load_old()
    new = dumpcs.parse(args.dump)
    matcher = deob.Matcher(old, new)
    matcher.seed_types()
    matcher.match_enums()
    matcher.match_types()
    matcher.match_members()
    print(f"  {len(matcher.new_to_old)} types mapped")

    naming = Naming(new, matcher)
    kinds: dict[str, dumpcs.DumpType] = {}
    for dumped in new.values():
        kinds[dumped.full_name] = dumped
        kinds.setdefault(dumped.short_name, dumped)

    def field_name_for(
        flat: str, field: dumpcs.Field, used_names: dict[str, int]
    ) -> str:
        recovered = matcher.field_names.get(flat, {}).get(field.offset)
        if not dumpcs.is_obfuscated(field.name):
            field_name = sanitize(field.name)
        elif recovered:
            field_name = sanitize(recovered)
        else:
            field_name = f"field_{field.offset:x}"
        if field_name in used_names:
            used_names[field_name] += 1
            field_name = f"{field_name}_{used_names[field_name]}"
        else:
            used_names[field_name] = 1
        return field_name

    # One authoritative name per field, shared by types.json and the C# tree.
    names_by_type: dict[str, list[str]] = {}
    for flat, dumped in new.items():
        used: dict[str, int] = {}
        names_by_type[flat] = [
            field_name_for(flat, field, used)
            for field in dumped.fields
            if not field.is_static
        ]

    entries = []
    for flat, dumped in new.items():
        # types.json offsets are relative to the field area (after the object
        # header); dump.cs prints absolute offsets.
        shift = 0 if dumped.kind.startswith(("struct", "enum")) else 0x10
        members = []
        field_index = 0
        for field in dumped.fields:
            if field.is_static:
                continue
            field_name = names_by_type[flat][field_index]
            field_index += 1
            members.append(
                {
                    "name": field_name,
                    "offset": max(field.offset - shift, 0),
                    "size": type_size(field.type, kinds, {}),
                    "type": "cs:" + naming.field_type(field.type),
                }
            )
        base_member = []
        is_value_type = dumped.kind.split("-")[0] in ("struct", "enum")
        base_name = (
            naming.resolve_base(dumped, dumped.bases[0])
            if dumped.bases and not is_value_type
            else ""
        )
        if base_name:
            base_member = [
                {"name": "", "offset": 0, "size": 0, "type": base_name.replace(".", "_") + "_Fields"}
            ]
        entries.append(
            {"name": naming.dotted[flat].replace(".", "_") + "_Fields",
             "members": base_member + members}
        )

    by_namespace: dict[str, list[str]] = defaultdict(list)
    import shutil as _shutil
    _shutil.rmtree(os.path.join(args.out, "sharpdump"), ignore_errors=True)
    _shutil.rmtree(os.path.join(args.out, "dump"), ignore_errors=True)
    os.makedirs(os.path.join(args.out, "sharpdump", "Assembly-CSharp"), exist_ok=True)
    written = 0
    for flat, dumped in new.items():
        emitted = naming.dotted[flat]
        namespace, _, short = emitted.rpartition(".")
        entry_name = naming.resolve_base(dumped, dumped.bases[0]) if dumped.bases else ""
        kind = dumped.kind.split("-")[0]
        if "-generic" in dumped.kind:
            continue
        body: list[str] = ["using System;", ""]
        if namespace:
            body.append(f"namespace {namespace} {{")
        body.append(f"public {kind} {shorten(short)}" + (f" : {entry_name}" if entry_name else ""))
        body.append("{")
        if kind == "enum":
            for value_name, value in dumped.enum_values:
                body.append(f"\t{sanitize(value_name)} = {value},")
            body.append("}") 
            if namespace:
                body.append("}")
            directory = os.path.join(
                args.out, "sharpdump", "Assembly-CSharp", *namespace.split(".") if namespace else []
            )
            if not namespace:
                directory = os.path.join(args.out, "sharpdump", "Assembly-CSharp")
            os.makedirs(directory, exist_ok=True)
            with open(os.path.join(directory, shorten(sanitize(short)) + ".cs"), "w", encoding="utf-8") as handle:
                handle.write("\n".join(body) + "\n")
            written += 1
            continue
        field_index = 0
        for field in dumped.fields:
            if field.is_static:
                continue
            field_name = names_by_type[flat][field_index]
            field_index += 1
            body.append(f'\t[FieldOffset(Offset = "{field.offset:#x}")]')
            body.append(f"\tpublic {naming.field_type(field.type)} {field_name};")
        index = 0
        names = matcher.method_names.get(flat, [])
        for position, method in enumerate(dumped.methods):
            name = names[position] if position < len(names) else ""
            if not name and not dumpcs.is_obfuscated(method.name):
                # Names that survived obfuscation are usable as-is.
                name = sanitize(method.name)
            if not name:
                # Unrecovered method: a wrapper would call a wrong name.
                continue
            params = ", ".join(
                f"{naming.field_type(p)} a{pos}" for pos, p in enumerate(method.params)
            )
            modifier = "public static" if method.is_static else "public"
            body.append('\t[Address(RVA = "0x0", Offset = "0x0", VA = "0x0")]')
            body.append(f"\t{modifier} {naming.rewrite(method.return_type)} {name}({params})")
            body.append("\t{")
            body.append("\t}")
            index += 1
        body.append("}")
        if namespace:
            body.append("}")

        directory = os.path.join(
            args.out, "sharpdump", "Assembly-CSharp", *namespace.split(".") if namespace else []
        )
        if not namespace:
            directory = os.path.join(args.out, "sharpdump", "Assembly-CSharp")
        os.makedirs(directory, exist_ok=True)
        with open(os.path.join(directory, shorten(sanitize(short)) + ".cs"), "w", encoding="utf-8") as handle:
            handle.write("\n".join(body) + "\n")
        written += 1

    os.makedirs(os.path.join(args.out, "dump"), exist_ok=True)
    with open(os.path.join(args.out, "dump", "types.json"), "w", encoding="utf-8") as handle:
        json.dump(entries, handle)

    print(f"  types.json entries: {len(entries)}")
    print(f"  C# files: {written}")
    print(f"written to {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
