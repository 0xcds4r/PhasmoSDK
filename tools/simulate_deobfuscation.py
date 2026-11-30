#!/usr/bin/env python3
"""Benchmarks the method matcher on a large, honest sample.

Methods whose names survived obfuscation have a known answer. Hiding those
names turns them into a test set of thousands of cases with real version drift:
the matcher must recover the same name from structure alone.

Usage: python3 tools/simulate_deobfuscation.py [--hide readable|all]
"""

from __future__ import annotations

import argparse
import copy
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import dumpcs  # noqa: E402
import deobfuscate as deob  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


NOISE_PREFIXES = (".", "get_", "set_", "add_", "remove_", "<")
NOISE_NAMES = {"MoveNext", "Dispose", "System.IDisposable.Dispose"}


def is_api_name(name: str) -> bool:
    """Compiler-generated and property accessor names are readable anyway."""
    if name in NOISE_NAMES or name.startswith(NOISE_PREFIXES):
        return False
    return not name.startswith("System.")


def fake_obfuscated(index: int) -> str:
    return f"\u0d00\u0d01hidden{index}"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--hide", choices=["readable", "all"], default="readable")
    args = parser.parse_args()

    old = deob.load_old()
    new = dumpcs.parse(os.path.join(ROOT, ".latest_dumps", "dump", "dump.cs"))

    matcher = deob.Matcher(old, new)
    matcher.seed_types()
    matcher.match_enums()
    matcher.match_types()

    # Hide names of methods that the reference can name, so every case has a
    # known answer. The clone keeps the original indices intact.
    ground_truth: dict[str, dict[int, str]] = {}
    masked: dict[str, dumpcs.DumpType] = {}
    for flat in matcher.new_to_old:
        dumped = new[flat]
        clone = copy.copy(dumped)
        clone.methods = [copy.copy(m) for m in dumped.methods]
        answers: dict[int, str] = {}
        for index, method in enumerate(clone.methods):
            original = dumped.methods[index].name
            hide = args.hide == "all" or (
                not dumpcs.is_obfuscated(original) and is_api_name(original)
            )
            if hide:
                answers[index] = original
            method.name = fake_obfuscated(index)
        if answers:
            ground_truth[flat] = answers
            masked[flat] = clone

    # Evaluate with the real matcher, swapping in the masked types.
    probe = deob.Matcher(old, new)
    probe.new_to_old = dict(matcher.new_to_old)
    probe.type_map = dict(matcher.type_map)
    probe.new = {**new, **masked}
    probe.match_members()

    correct = wrong = missed = 0
    examples: list[str] = []
    for flat, answers in ground_truth.items():
        names = probe.method_names.get(flat, [])
        for index, expected in answers.items():
            got = names[index] if index < len(names) else ""
            if got == expected:
                correct += 1
            elif not got:
                missed += 1
            else:
                wrong += 1
                if len(examples) < 8:
                    examples.append(f"{flat}: expected {expected}, got {got}")

    total = correct + wrong + missed
    precision = 100.0 * correct / max(correct + wrong, 1)
    recall = 100.0 * correct / max(total, 1)
    print(f"cases: {total}  (hide={args.hide})")
    print(f"correct={correct}  wrong={wrong}  unassigned={missed}")
    print(f"precision={precision:.1f}%  recall={recall:.1f}%")
    for entry in examples:
        print("  ", entry)
    return 0


if __name__ == "__main__":
    sys.exit(main())
