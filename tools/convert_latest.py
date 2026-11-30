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
            for source in {dumped.full_name, dumped.name}:
                if source and source != emitted:
                    self.renames.append((source, emitted))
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
                short = old_flat
                if dumped.parent:
                    parent_flat = self._parent_flat(dumped)
                    parent_old = self.matcher.new_to_old.get(parent_flat)
                    if parent_old and old_flat.startswith(parent_old + "_"):
                        short = old_flat[len(parent_old) + 1:]
                else:
                    prefix = (dumped.namespace + "_") if dumped.namespace else ""
                    if prefix and old_flat.startswith(prefix):
                        short = old_flat[len(prefix):]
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

    entries = []
    for flat, dumped in new.items():
        # types.json offsets are relative to the field area (after the object
        # header); dump.cs prints absolute offsets.
        shift = 0 if dumped.kind.startswith(("struct", "enum")) else 0x10
        members = []
        for field in dumped.fields:
            if field.is_static:
                continue
            members.append(
                {
                    "name": sanitize(field.name) if not dumpcs.is_obfuscated(field.name)
                    else f"field_{field.offset:x}",
                    "offset": max(field.offset - shift, 0),
                    "size": type_size(field.type, kinds, {}),
                    "type": "cs:" + naming.rewrite(field.type),
                }
            )
        base_member = []
        if dumped.bases:
            base_flat = naming.rewrite(dumped.bases[0]).replace(".", "_")
            base_member = [{"name": "", "offset": 0, "size": 0, "type": base_flat + "_Fields"}]
        entries.append(
            {"name": naming.dotted[flat].replace(".", "_") + "_Fields",
             "members": base_member + members}
        )

    by_namespace: dict[str, list[str]] = defaultdict(list)
    os.makedirs(os.path.join(args.out, "sharpdump", "Assembly-CSharp"), exist_ok=True)
    written = 0
    for flat, dumped in new.items():
        emitted = naming.dotted[flat]
        namespace, _, short = emitted.rpartition(".")
        entry_name = naming.rewrite(dumped.bases[0]) if dumped.bases else ""
        kind = dumped.kind.split("-")[0]
        if "-generic" in dumped.kind:
            continue
        body: list[str] = ["using System;", ""]
        if namespace:
            body.append(f"namespace {namespace} {{")
        body.append(f"public {kind} {shorten(short)}" + (f" : {entry_name}" if entry_name else ""))
        body.append("{")
        for field in dumped.fields:
            if field.is_static:
                continue
            field_name = (
                sanitize(field.name)
                if not dumpcs.is_obfuscated(field.name)
                else f"field_{field.offset:x}"
            )
            body.append(f'\t[FieldOffset(Offset = "{field.offset:#x}")]')
            body.append(f"\tpublic {naming.rewrite(field.type)} {field_name};")
        index = 0
        names = matcher.method_names.get(flat, [])
        for position, method in enumerate(dumped.methods):
            name = names[position] if position < len(names) else ""
            if not name:
                continue
            params = ", ".join(
                f"{naming.rewrite(p)} a{pos}" for pos, p in enumerate(method.params)
            )
            modifier = "public static" if method.is_static else "public"
            body.append('\t[Address(RVA = "0x0", Offset = "0x0", VA = "0x0")]')
            body.append(
                f"\t{modifier} {naming.rewrite(method.return_type)} {name}({params}) {{ }}"
            )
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

    with open(os.path.join(args.out, "types.json"), "w", encoding="utf-8") as handle:
        json.dump(entries, handle)

    print(f"  types.json entries: {len(entries)}")
    print(f"  C# files: {written}")
    print(f"written to {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
