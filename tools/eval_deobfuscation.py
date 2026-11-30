#!/usr/bin/env python3
"""Measures deobfuscation quality against ground truth encoded in the game.

Unity keeps `[FormerlySerializedAs("oldName")]` on fields it renamed, so the
attribute gives a semantic name that also exists in the reference SDK. For every
hint whose name exists in the reference type we check whether the deobfuscator
assigned exactly that name to the same field, which yields precision and recall
numbers instead of a guess.

Usage: python3 tools/eval_deobfuscation.py
"""

from __future__ import annotations

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import dumpcs  # noqa: E402
import deobfuscate as deob  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def main() -> int:
    old = deob.load_old()
    new = dumpcs.parse(os.path.join(ROOT, ".latest_dumps", "dump", "dump.cs"))

    matcher = deob.Matcher(old, new)
    matcher.seed_types()
    matcher.match_enums()
    matcher.match_types()
    matcher.match_members()

    candidates = 0
    correct = 0
    missing = 0
    mismatched: list[str] = []

    for flat, dumped in new.items():
        old_flat = matcher.new_to_old.get(flat)
        if old_flat is None:
            continue
        reference = old[old_flat]
        reference_names = {name for _offset, _kind, _type, name in reference.fields if name}
        assigned = matcher.field_names.get(flat, {})
        for field in dumped.fields:
            hint = field.formerly_serialized_as
            if not hint or hint not in reference_names or field.is_static:
                continue
            candidates += 1
            got = assigned.get(field.offset)
            if got == hint:
                correct += 1
            elif got is None:
                missing += 1
                mismatched.append(f"{flat}.{field.offset:#x}: expected {hint}, unassigned")
            else:
                mismatched.append(f"{flat}.{field.offset:#x}: expected {hint}, got {got}")

    precision = 100.0 * correct / max(correct + (len(mismatched) - missing), 1)
    recall = 100.0 * correct / max(candidates, 1)
    print(f"ground-truth field hints: {candidates}")
    print(f"correct: {correct}  unassigned: {missing}  wrong: {len(mismatched) - missing}")
    print(f"precision: {precision:.1f}%  recall: {recall:.1f}%")
    for entry in mismatched[:15]:
        print("  ", entry)

    # Second ground truth: methods whose names survived obfuscation. The
    # matcher must not contradict them, so they measure alignment accuracy.
    method_ok = method_wrong = method_miss = 0
    method_examples: list[str] = []
    for flat, old_flat in matcher.new_to_old.items():
        reference = old[old_flat]
        dumped = new[flat]
        reference_names = {name for _s, _r, _p, name in reference.methods}
        assigned = matcher.method_names.get(flat, [""] * len(dumped.methods))
        for index, method in enumerate(dumped.methods):
            if dumpcs.is_obfuscated(method.name) or method.name not in reference_names:
                continue
            got = assigned[index] if index < len(assigned) else ""
            if got == method.name:
                method_ok += 1
            elif not got:
                method_miss += 1
            else:
                method_wrong += 1
                if len(method_examples) < 5:
                    method_examples.append(f"{flat}: expected {method.name}, got {got}")
    # Third check: fields whose names survived obfuscation. A heuristic must
    # not contradict them any more than a method heuristic may.
    field_ok = field_wrong = 0
    field_examples: list[str] = []
    for flat, old_flat in matcher.new_to_old.items():
        dumped = new[flat]
        assigned = matcher.field_names.get(flat, {})
        for field in dumped.fields:
            if field.is_static or dumpcs.is_obfuscated(field.name):
                continue
            hint = assigned.get(field.offset)
            if not hint:
                continue
            if hint == field.name:
                field_ok += 1
            else:
                field_wrong += 1
                if len(field_examples) < 5:
                    field_examples.append(f"{flat}.{field.offset:#x}: expected {field.name}, got {hint}")
    field_precision = 100.0 * field_ok / max(field_ok + field_wrong, 1)
    print(
        f"fields verified against surviving names: {field_ok + field_wrong} "
        f"(correct {field_ok}, wrong {field_wrong})"
    )
    print(f"field precision: {field_precision:.1f}%")
    for entry in field_examples:
        print("  ", entry)

    method_precision = 100.0 * method_ok / max(method_ok + method_wrong, 1)
    print(
        f"methods verified against surviving names: {method_ok + method_wrong} "
        f"(correct {method_ok}, wrong {method_wrong}, unassigned {method_miss})"
    )
    print(f"method precision: {method_precision:.1f}%")
    for entry in method_examples:
        print("  ", entry)
    return 0


if __name__ == "__main__":
    sys.exit(main())
