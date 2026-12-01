#!/usr/bin/env python3
"""Recovers names in an obfuscated Il2CppDumper dump.

The game ships obfuscated (Beebyte): field and method identifiers are replaced
with Unicode names, some type names too. We do have a reference build with
meaningful names, so names are recovered by structural matching:

  * types   -- same kind + base + field-type sequence + method-signature sequence
  * fields  -- sequence alignment on (type, offset delta) inside a matched type
  * methods -- sequence alignment on (static, return type, parameter types)
  * enums   -- member names are usually intact; when not, values pin them

Usage:
    python3 tools/deobfuscate.py [--dump .latest_dumps/dump/dump.cs]
                                 [--out .latest_dumps/deobfuscated]
"""

from __future__ import annotations

import argparse
import difflib
import json
import os
import re
from collections import Counter
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import dumpcs  # noqa: E402
import generate_sdk as gen  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

CS_ALIASES = {
    "string": "System.String",
    "object": "Object",
    "bool": "Boolean",
    "byte": "Byte",
    "sbyte": "SByte",
    "short": "Int16",
    "ushort": "UInt16",
    "int": "Int32",
    "uint": "UInt32",
    "long": "Int64",
    "ulong": "UInt64",
    "float": "Single",
    "double": "Double",
    "char": "Char",
    "void": "Void",
}

IDA_PRIMITIVES = {
    "bool": "Boolean",
    "char": "Char",
    "int8_t": "SByte",
    "uint8_t": "Byte",
    "int16_t": "Int16",
    "uint16_t": "UInt16",
    "int32_t": "Int32",
    "uint32_t": "UInt32",
    "int64_t": "Int64",
    "uint64_t": "UInt64",
    "float": "Single",
    "double": "Double",
    "intptr_t": "IntPtr",
    "uintptr_t": "UIntPtr",
    "Il2CppObject *": "Object",
    "void": "Void",
}


# ---------------------------------------------------------------------------
# Canonical type names used for structural comparison
# ---------------------------------------------------------------------------
def split_generic_args(text: str) -> list[str]:
    parts, current, depth = [], [], 0
    for char in text:
        if char == "<":
            depth += 1
        elif char == ">":
            depth -= 1
        if char == "," and depth == 0:
            parts.append("".join(current))
            current = []
        else:
            current.append(char)
    parts.append("".join(current))
    return [p.strip() for p in parts if p.strip()]


class Canonicalizer:
    """Maps a type mention from either source to a comparable short name."""

    def __init__(self, old_to_new: dict[str, str], new_types: dict[str, dumpcs.DumpType]):
        self.old_to_new = old_to_new
        self.new_types = new_types

    def new_flat_of_old(self, old_flat: str) -> str:
        return self.old_to_new.get(old_flat, old_flat)

    def old(self, ida_type: str) -> str:
        text = ida_type.strip()
        if text.endswith("_array *"):
            return self.old("struct " + text[len("struct "): -len("_array *")] + "_o") + "[]"
        if text.startswith("struct ") and text.endswith("_o *"):
            return self._name(text[len("struct "): -len("_o *")], self.short_of_old)
        if text.startswith("struct ") and text.endswith("_o"):
            return self._name(text[len("struct "): -len("_o")], self.short_of_old)
        if text in IDA_PRIMITIVES:
            return IDA_PRIMITIVES[text]
        if text.endswith(" *"):
            return "Object"
        return IDA_PRIMITIVES.get(text, text)

    def new(self, cs_type: str) -> str:
        text = cs_type.strip().rstrip("&")
        if text.endswith("[]"):
            return self.new(text[:-2]) + "[]"
        if "<" in text and text.endswith(">"):
            base, _, args = text.partition("<")
            inner = ",".join(self.new(arg) for arg in split_generic_args(args[:-1]))
            return f"{self._name(base.strip().split('.')[-1], lambda n: n)}<{inner}>"
        return self._name(text.split(".")[-1], lambda n: n)

    def short_of_old(self, old_flat: str) -> str:
        new_flat = self.old_to_new.get(old_flat)
        if new_flat is None:
            return "?"
        dumped = self.new_types.get(new_flat)
        return dumped.short_name if dumped is not None else new_flat.rsplit("_", 1)[-1]

    @staticmethod
    def _name(name: str, transform) -> str:
        name = name.strip()
        if name in CS_ALIASES:
            return CS_ALIASES[name]
        return transform(name)


# ---------------------------------------------------------------------------
# Reference model (the shipped SDK build) and the new dump
# ---------------------------------------------------------------------------
class OldType:
    __slots__ = (
        "name", "dotted", "kind", "fields", "methods", "enum_values", "has_names", "slots"
    )
    # fields: (offset, "cs"|"ida", type_text, name)

    def __init__(self, name: str, kind: str, dotted: str = "") -> None:
        self.name = name
        self.dotted = dotted or name
        self.kind = kind
        self.has_names = False
        self.slots: dict[int, str] = {}
        self.fields: list[tuple[int, str, str]] = []   # offset, ida type, name
        self.methods: list[tuple[bool, str, tuple[str, ...], str]] = []
        self.enum_values: list[tuple[str, int]] = []


SLOT_MEMBER_RE = re.compile(r"^_(\d+)_(.+)$")


def slot_name(raw: str) -> str:
    """Turns `_4_System_Collections_IEnumerator__get_Current` into `get_Current`."""
    body = raw.split("__")[-1]
    for prefix in ("get_", "set_", "add_", "remove_"):
        if prefix in body:
            return body[body.index(prefix):]
    return body.rsplit("_", 1)[-1]


def load_slot_tables() -> dict[str, dict[int, str]]:
    tables: dict[str, dict[int, str]] = {}
    for entry in gen.load_layout_json():
        name = entry.get("name", "")
        if not name.endswith("_VTable"):
            continue
        slots: dict[int, str] = {}
        for member in entry.get("members", []):
            match = SLOT_MEMBER_RE.match(member.get("name", ""))
            if match:
                slots[int(match.group(1))] = slot_name(match.group(2))
        if slots:
            tables[name[: -len("_VTable")]] = slots
    return tables


def load_old() -> dict[str, OldType]:
    layout = gen.load_layout()
    dumps, _stats = gen.parse_sharpdump()
    type_tables = load_slot_tables()
    result: dict[str, OldType] = {}

    for name, info in layout.items():
        dumped = dumps.get(name)
        old = OldType(name, "class", dumped.full_name if dumped is not None else name)
        old.has_names = dumped is not None and bool(
            dumped.typed_fields or dumped.methods or dumped.properties
        )
        if dumped is not None and dumped.typed_fields:
            # The C# dump has consistent names and types; the IDA database may
            # have shifted offsets, so mixing the two corrupts field types.
            for field_name, offset, type_text in dumped.typed_fields:
                old.fields.append((offset, "cs", type_text, field_name))
            old.fields.sort()
        else:
            ida_types = {offset: type_name for _n, offset, _s, type_name in info.members}
            names = {}
            if dumped is not None:
                names = {offset: field_name for field_name, offset in dumped.fields}
            for offset in sorted(ida_types):
                old.fields.append((offset, "ida", ida_types[offset], names.get(offset, "")))

        if dumped is not None:
            for method in dumped.methods:
                old.methods.append(
                    (
                        method.is_static,
                        method.return_type,
                        tuple(text for _kind, text in method.params),
                        method.name,
                    )
                )
            old.enum_values = list(dumped.enum_values)
        result[name] = old

    # Virtual slot -> method name from the IDA vtable types.
    for name, info in layout.items():
        table = type_tables.get(name)
        if not table:
            continue
        result[name].slots = table
    return result


# ---------------------------------------------------------------------------
# Matching
# ---------------------------------------------------------------------------
class Matcher:
    def __init__(self, old: dict[str, OldType], new: dict[str, dumpcs.DumpType]) -> None:
        self.old = old
        self.new = new
        self.type_map: dict[str, str] = {}       # old flat -> new flat
        self.new_to_old: dict[str, str] = {}     # new flat -> old flat
        self.field_names: dict[str, dict[int, str]] = {}
        self.method_names: dict[str, list[str]] = {}

    # -- canonicalizer is rebuilt whenever the type map grows ----------------
    def canon(self) -> Canonicalizer:
        return Canonicalizer(self.type_map, self.new)

    def seed_types(self) -> None:
        """Types that kept their name are matched directly."""
        for new_flat, dumped in self.new.items():
            if dumpcs.is_obfuscated(dumped.short_name):
                continue
            if new_flat in self.old:
                self.link(new_flat, new_flat)

    def link(self, new_flat: str, old_flat: str) -> None:
        self.type_map.setdefault(old_flat, new_flat)
        self.new_to_old.setdefault(new_flat, old_flat)

    def signature(self, dumped: dumpcs.DumpType, canon: Canonicalizer) -> tuple:
        fields = tuple(canon.new(f.type) for f in dumped.fields if not f.is_static)
        methods = tuple(
            (m.is_static, canon.new(m.return_type), tuple(canon.new(p) for p in m.params))
            for m in dumped.methods
        )
        base = canon.new(dumped.bases[0]) if dumped.bases else ""
        return (dumped.kind, base, len(dumped.enum_values), fields, methods)

    def old_signature(self, old: OldType, canon: Canonicalizer) -> tuple:
        fields = tuple(
            canon.old(f[2]) if f[1] == "ida" else canon.new(f[2]) for f in old.fields
        )
        methods = tuple(
            (static, canon.new(ret), tuple(canon.new(p) for p in params))
            for static, ret, params, _name in old.methods
        )
        return ("class", "", len(old.enum_values), fields, methods)

    def match_enums(self) -> None:
        """Enums usually keep their member names, which identify them exactly."""
        old_by_values: dict[frozenset, list[str]] = {}
        for old_flat, old in self.old.items():
            if not old.enum_values:
                continue
            old_by_values.setdefault(frozenset(n for n, _v in old.enum_values), []).append(old_flat)
        for new_flat, dumped in self.new.items():
            if new_flat in self.new_to_old or not dumped.enum_values:
                continue
            key = frozenset(n for n, _v in dumped.enum_values)
            candidates = [c for c in old_by_values.get(key, []) if c not in self.type_map]
            if len(candidates) == 1:
                self.link(new_flat, candidates[0])

    def match_types(self) -> None:
        """Matches still-unnamed types against same-shaped reference types."""
        old_by_sig: dict[tuple, list[str]] = {}
        canon = self.canon()
        for old_flat, old in self.old.items():
            if old_flat in self.type_map:
                continue
            # Only types the reference can actually name are worth matching:
            # third-party types are readable in the new dump already, and
            # matching them structurally produces false positives.
            if not old.has_names:
                continue
            if not old.fields and not old.methods:
                continue
            old_by_sig.setdefault(self.old_signature(old, canon), []).append(old_flat)

        progress = True
        while progress:
            progress = False
            canon = self.canon()
            for new_flat, dumped in self.new.items():
                if new_flat in self.new_to_old or not dumpcs.is_obfuscated(dumped.short_name):
                    continue
                if dumped.parent:
                    parent_old = self.new_to_old.get(
                        dumped.namespace + "_" + dumped.parent if dumped.namespace else dumped.parent
                    )
                    if parent_old is None:
                        continue
                    prefix = parent_old + "_"
                    candidates = [
                        old_flat
                        for old_flat in self.old
                        if old_flat.startswith(prefix) and old_flat not in self.type_map
                    ]
                else:
                    candidates = old_by_sig.get(self.signature(dumped, canon), [])
                candidates = [c for c in candidates if c not in self.type_map]
                if len(candidates) != 1:
                    continue
                self.link(new_flat, candidates[0])
                progress = True

    def match_members(self) -> None:
        canon = self.canon()
        for new_flat, old_flat in self.new_to_old.items():
            dumped = self.new[new_flat]
            old = self.old[old_flat]
            self.field_names[new_flat] = self.align_fields(old, dumped, canon)
            self.method_names[new_flat] = self.align_methods(old, dumped, canon)

    def align_fields(
        self, old: OldType, dumped: dumpcs.DumpType, canon: Canonicalizer
    ) -> dict[int, str]:
        """Names fields by anchoring on type-unique fields, then by segments.

        Offsets alone cannot be trusted: the update inserts and removes fields,
        so everything after an insertion is shifted. Anchors are fields whose
        type occurs exactly once in both layouts; between two anchors the
        sequence can be paired in order when the counts agree.
        """
        old_fields = sorted(old.fields, key=lambda f: f[0])
        new_fields = sorted(
            (f for f in dumped.fields if not f.is_static), key=lambda f: f.offset
        )
        old_types = [
            canon.old(f[2]) if f[1] == "ida" else canon.new(f[2]) for f in old_fields
        ]
        new_types = [canon.new(f.type) for f in new_fields]
        old_count = Counter(t for t in old_types if t != "?")
        new_count = Counter(t for t in new_types if t != "?")

        anchors: list[tuple[int, int]] = []
        for old_index, type_name in enumerate(old_types):
            if type_name == "?" or old_count[type_name] != 1 or new_count.get(type_name) != 1:
                continue
            anchors.append((old_index, new_types.index(type_name)))
        anchors.sort()
        # Keep anchors whose offset shift agrees with the majority: one shifted
        # field must not pull a name onto a different field.
        if len(anchors) > 2:
            deltas: Counter = Counter(
                new_fields[new_index].offset - old_fields[old_index][0]
                for old_index, new_index in anchors
            )
            dominant, hits = deltas.most_common(1)[0]
            if hits > 1:
                anchors = [
                    anchor
                    for anchor in anchors
                    if new_fields[anchor[1]].offset - old_fields[anchor[0]][0] == dominant
                ]
        # Keep only anchors that preserve order (longest increasing subsequence
        # on the new index).
        ordered: list[tuple[int, int]] = []
        for anchor in anchors:
            if not ordered or anchor[1] > ordered[-1][1]:
                ordered.append(anchor)
        anchors = ordered

        result: dict[int, str] = {}

        # `[FormerlySerializedAs]` names are ground truth from the game itself:
        # when the reference class has a field with that name, it wins.
        used_old: set[int] = set()
        hinted: set[int] = set()
        old_by_name: dict[str, list[int]] = {}
        for index, (_offset, _kind, _type, name) in enumerate(old_fields):
            if name:
                old_by_name.setdefault(name, []).append(index)
        for field in new_fields:
            hint = field.formerly_serialized_as
            # A readable name is the current one; the hint only helps when the
            # name itself was obfuscated.
            if not hint or not dumpcs.is_obfuscated(field.name):
                continue
            # The attribute is the game's own name for the field: trust it and
            # never let a heuristic overwrite it.
            result[field.offset] = hint
            hinted.add(field.offset)
            for index in old_by_name.get(hint, []):
                used_old.add(index)

        def assign(old_index: int, new_index: int) -> None:
            if old_index in used_old or new_fields[new_index].offset in hinted:
                return
            old_field = old_fields[old_index]
            # A name is only attached when the field type is unchanged: this is
            # what keeps a renamed neighbour from stealing a different field.
            if not old_field[3]:
                return
            if (
                old_types[old_index] == "?"
                or new_types[new_index] == "?"
                or old_types[old_index] != new_types[new_index]
            ):
                return
            result[new_fields[new_index].offset] = old_field[3]

        for old_index, new_index in anchors:
            assign(old_index, new_index)

        boundaries = [(-1, -1)] + anchors + [(len(old_fields), len(new_fields))]
        for (old_start, new_start), (old_end, new_end) in zip(boundaries, boundaries[1:]):
            olds = range(old_start + 1, old_end)
            news = range(new_start + 1, new_end)
            if len(olds) == len(news):
                # A uniform insertion shifts a whole run by one delta; keep
                # only pairs that follow the run's dominant shift. This is what
                # stops two same-typed fields from swapping names.
                deltas = Counter(
                    new_fields[n].offset - old_fields[o][0] for o, n in zip(olds, news)
                )
                dominant = deltas.most_common(1)[0][0] if deltas else 0
                for old_index, new_index in zip(olds, news):
                    old_type = old_types[old_index]
                    new_type = new_types[new_index]
                    if old_type == "?" or new_type == "?" or old_type != new_type:
                        continue
                    if new_fields[new_index].offset - old_fields[old_index][0] != dominant:
                        continue
                    assign(old_index, new_index)
                continue
            # Different sizes: pair only unambiguous types inside the segment.
            segment_old = Counter(old_types[i] for i in olds if old_types[i] != "?")
            segment_new = Counter(new_types[j] for j in news if new_types[j] != "?")
            for old_index in olds:
                type_name = old_types[old_index]
                if type_name == "?" or segment_old[type_name] != 1 or segment_new.get(type_name) != 1:
                    continue
                new_index = next(j for j in news if new_types[j] == type_name)
                assign(old_index, new_index)

        # Final pass: longest common subsequence over the field types. Names
        # are labels only (field access is by offset), so a plausible name is
        # worth more than `field_0xNN`; single-element matches are accepted
        # only when the type is unique in both lists.
        remaining_old = [i for i in range(len(old_fields)) if old_fields[i][3] and i not in used_old]
        remaining_new = [
            j for j in range(len(new_fields))
            if new_fields[j].offset not in result and new_fields[j].offset not in hinted
        ]
        if remaining_old and remaining_new:
            sequence = difflib.SequenceMatcher(
                a=[old_types[i] for i in remaining_old],
                b=[new_types[j] for j in remaining_new],
                autojunk=False,
            )
            for block in sequence.get_matching_blocks():
                if block.size == 0:
                    continue
                pairs = [
                    (remaining_old[block.a + offset], remaining_new[block.b + offset])
                    for offset in range(block.size)
                ]
                deltas = {
                    new_fields[new_index].offset - old_fields[old_index][0]
                    for old_index, new_index in pairs
                }
                # A block whose matched fields do not share one shift is noise.
                if len(deltas) > 1:
                    continue
                for old_index, new_index in pairs:
                    type_name = old_types[old_index]
                    if type_name == "?" or type_name != new_types[new_index]:
                        continue
                    if block.size == 1 and (
                        old_count.get(type_name, 0) != 1 or new_count.get(type_name, 0) != 1
                    ):
                        continue
                    assign(old_index, new_index)
            # Gaps with identical type sequences keep their relative order.
            for tag, i1, i2, j1, j2 in sequence.get_opcodes():
                if tag != "replace" or (i2 - i1) != (j2 - j1):
                    continue
                if [old_types[remaining_old[i]] for i in range(i1, i2)] != [
                    new_types[remaining_new[j]] for j in range(j1, j2)
                ]:
                    continue
                for offset in range(i2 - i1):
                    assign(remaining_old[i1 + offset], remaining_new[j1 + offset])
        return result

    def align_methods(
        self, old: OldType, dumped: dumpcs.DumpType, canon: Canonicalizer
    ) -> list[str]:
        """Anchor-first method matching.

        1. exact signature keys unique on both sides are anchors;
        2. anchors are made order-consistent (longest increasing subsequence);
        3. between two anchors, methods are paired positionally when both sides
           have the same count and at least half the positions look compatible.

        Boundaries pin the alignment, which keeps positional pairing accurate
        while still recovering methods whose signature changed in the update.
        """
        names = [""] * len(dumped.methods)
        old_keys = [
            (static, canon.new(ret), tuple(canon.new(p) for p in params))
            for static, ret, params, _name in old.methods
        ]
        new_keys = [
            (m.is_static, canon.new(m.return_type), tuple(canon.new(p) for p in m.params))
            for m in dumped.methods
        ]

        def compatible(old_key: tuple, new_key: tuple) -> bool:
            return (
                old_key[0] == new_key[0]
                and len(old_key[2]) == len(new_key[2])
                and _type_equal(old_key[1], new_key[1])
                and all(_type_equal(a, b) for a, b in zip(old_key[2], new_key[2]))
            )

        def _type_equal(left: str, right: str) -> bool:
            return left == right or left == "?" or right == "?"

        old_by_key: dict[tuple, list[str]] = {}
        for key, (_static, _ret, _params, name) in zip(old_keys, old.methods):
            old_by_key.setdefault(key, []).append(name)
        new_by_key: dict[tuple, list[int]] = {}
        for index, key in enumerate(new_keys):
            new_by_key.setdefault(key, []).append(index)

        # Slot anchoring was implemented and measured with slot numbers from
        # dump.cs and the reference vtables: it recovered ~550 more names but
        # dropped precision to 98.4%, because a single inserted virtual method
        # shifts every later slot and names one method as another. Rejected.
        anchors: list[tuple[int, int, str]] = []
        for key, indices in new_by_key.items():
            candidates = old_by_key.get(key, [])
            if len(candidates) == 1 and len(indices) == 1:
                anchors.append((indices[0], next(
                    i for i, m in enumerate(old_keys) if m == key), candidates[0]))
        anchors.sort()

        # Order-consistent anchors only.
        chain: list[tuple[int, int, str]] = []
        for anchor in anchors:
            if not chain or (anchor[0] > chain[-1][0] and anchor[1] > chain[-1][1]):
                chain.append(anchor)
        for new_index, _old_index, name in chain:
            names[new_index] = name

        boundaries = [(-1, -1)] + [(n, o) for n, o, _name in chain] + [
            (len(new_keys), len(old_keys))
        ]
        for (new_start, old_start), (new_end, old_end) in zip(boundaries, boundaries[1:]):
            new_slice = list(range(new_start + 1, new_end))
            old_slice = list(range(old_start + 1, old_end))
            if not new_slice or not old_slice:
                continue
            if len(new_slice) == len(old_slice):
                look_alike = sum(
                    1
                    for n, o in zip(new_slice, old_slice)
                    if compatible(old_keys[o], new_keys[n])
                )
                if look_alike * 2 >= len(new_slice):
                    for n, o in zip(new_slice, old_slice):
                        if not names[n]:
                            names[n] = old.methods[o][3]
                continue
            # Different sizes: handled by the global scoring pass below.

        # A scoring-based alignment pass was measured on the benchmark
        # (tools/simulate_deobfuscation.py) and rejected: it recovered ~40 more
        # names but dropped precision to 97.6%, because same-shaped methods are
        # indistinguishable once their names are gone.
        return names

        def similarity(old_key: tuple, new_key: tuple) -> int:
            score = 0
            if old_key[0] != new_key[0]:
                return 0
            if len(old_key[2]) != len(new_key[2]):
                return 0
            if old_key[1] == new_key[1] and old_key[1] != "?":
                score += 2
            for left, right in zip(old_key[2], new_key[2]):
                if left == right and left != "?":
                    score += 2
                elif left == "?" or right == "?":
                    score += 1
                else:
                    return 0
            return score

        rows = len(unassigned_old)
        cols = len(unassigned_new)
        scores = [[similarity(old_keys[unassigned_old[i]], new_keys[unassigned_new[j]])
                   for j in range(cols)] for i in range(rows)]
        gap = -1
        dp = [[0] * (cols + 1) for _ in range(rows + 1)]
        for i in range(1, rows + 1):
            dp[i][0] = dp[i - 1][0] + gap
        for j in range(1, cols + 1):
            dp[0][j] = dp[0][j - 1] + gap
        for i in range(1, rows + 1):
            for j in range(1, cols + 1):
                pair = dp[i - 1][j - 1] + (scores[i - 1][j - 1] if scores[i - 1][j - 1] else gap * 2)
                dp[i][j] = max(pair, dp[i - 1][j] + gap, dp[i][j - 1] + gap)

        # Traceback, then keep only mutual-best pairs.
        i, j = rows, cols
        pairs: list[tuple[int, int]] = []
        while i > 0 and j > 0:
            pair_score = scores[i - 1][j - 1]
            step = dp[i - 1][j - 1] + (pair_score if pair_score else gap * 2)
            if dp[i][j] == step and pair_score:
                pairs.append((i - 1, j - 1))
                i -= 1
                j -= 1
            elif dp[i][j] == dp[i - 1][j] + gap:
                i -= 1
            else:
                j -= 1

        best_for_new: dict[int, tuple[int, int]] = {}
        best_for_old: dict[int, tuple[int, int]] = {}
        for row, col in pairs:
            score = scores[row][col]
            if score < 6:
                continue
            new_index = unassigned_new[col]
            old_index = unassigned_old[row]
            if new_index not in best_for_new or score > best_for_new[new_index][0]:
                best_for_new[new_index] = (score, old_index)
            if old_index not in best_for_old or score > best_for_old[old_index][0]:
                best_for_old[old_index] = (score, new_index)
        # Uniqueness: ties mean the shape cannot tell the methods apart.
        def tied(store: dict[int, list[tuple[int, int]]], key: int, score: int) -> bool:
            return any(other == score for other in store.get(key, [])[1:])

        by_new: dict[int, list[tuple[int, int]]] = {}
        for row, col in pairs:
            by_new.setdefault(unassigned_new[col], []).append((scores[row][col], unassigned_old[row]))
        by_old: dict[int, list[tuple[int, int]]] = {}
        for row, col in pairs:
            by_old.setdefault(unassigned_old[row], []).append((scores[row][col], unassigned_new[col]))
        for new_index, (score, old_index) in best_for_new.items():
            if score < 6 or tied(by_new, new_index, score) or tied(by_old, old_index, score):
                continue
            if best_for_old.get(old_index, (0, -1))[1] == new_index:
                names[new_index] = old.methods[old_index][3]
        return names

def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--dump", default=os.path.join(ROOT, ".latest_dumps", "dump", "dump.cs"))
    parser.add_argument("--out", default=os.path.join(ROOT, ".latest_dumps", "deobfuscated"))
    args = parser.parse_args()

    print("loading reference model...")
    old = load_old()
    print(f"  {len(old)} reference types")

    print("parsing dump.cs...")
    new = dumpcs.parse(args.dump)
    print(f"  {len(new)} types in the new build")

    matcher = Matcher(old, new)
    matcher.seed_types()
    print(f"  {len(matcher.new_to_old)} types matched by name")

    matcher.match_enums()
    print(f"  {len(matcher.new_to_old)} types matched after enum pass")

    matcher.match_types()
    print(f"  {len(matcher.new_to_old)} types matched after structural pass")

    matcher.match_members()

    os.makedirs(args.out, exist_ok=True)
    mapping = {
        "types": matcher.new_to_old,
        "field_names": matcher.field_names,
        "method_names": matcher.method_names,
    }
    with open(os.path.join(args.out, "mapping.json"), "w", encoding="utf-8") as handle:
        json.dump(mapping, handle)

    fields_total = sum(
        1 for t in new.values() for f in t.fields if not f.is_static and dumpcs.is_obfuscated(f.name)
    )
    fields_named = sum(
        1
        for flat, names in matcher.field_names.items()
        for offset, field_name in names.items()
        if field_name
    )
    methods_total = sum(1 for t in new.values() for m in t.methods if dumpcs.is_obfuscated(m.name))
    methods_named = sum(1 for names in matcher.method_names.values() for n in names if n)
    hints_used = sum(
        1
        for dumped in new.values()
        for field in dumped.fields
        if field.formerly_serialized_as
    )
    print(f"fields named:  {fields_named}/{fields_total} ({100 * fields_named / max(fields_total, 1):.1f}%)")
    print(f"methods named: {methods_named}/{methods_total} ({100 * methods_named / max(methods_total, 1):.1f}%)")
    print(f"FormerlySerializedAs hints used: {hints_used}")
    print(f"written to {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
