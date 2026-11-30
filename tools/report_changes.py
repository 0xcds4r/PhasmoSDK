#!/usr/bin/env python3
"""Structural diff between the SDK reference build and a newer game build.

Reports, per class, which fields and methods appeared, disappeared or moved, and
which names the deobfuscator managed to recover. Output goes to
`.latest_dumps/deobfuscated/report.txt`.
"""

from __future__ import annotations

import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import deobfuscate as deob  # noqa: E402
import dumpcs  # noqa: E402
import generate_sdk as gen  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

INTERESTING = [
    "Player", "GhostAI", "LevelRoom", "Evidence", "GameController", "LevelController",
    "PlayerSanity", "PlayerStats", "GhostInfo", "EvidenceController", "JournalController",
    "Equipment", "CursedItem", "MapController", "SaveFileController",
]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--dump", default=os.path.join(ROOT, ".latest_dumps", "dump", "dump.cs"))
    parser.add_argument("--out", default=os.path.join(ROOT, ".latest_dumps", "deobfuscated"))
    args = parser.parse_args()

    old = deob.load_old()
    dumps, _stats = gen.parse_sharpdump()
    game_types = {name for name in dumps}
    new = dumpcs.parse(args.dump)

    matcher = deob.Matcher(old, new)
    matcher.seed_types()
    matcher.match_types()
    matcher.match_members()
    canon = matcher.canon()

    lines: list[str] = []
    lines.append(f"reference types: {len(old)}")
    lines.append(f"reference game types: {len(game_types)}")
    lines.append(f"new build types: {len(new)}")
    lines.append(f"types matched: {len(matcher.new_to_old)}")
    lines.append("")

    missing = sorted(game_types - set(new))
    lines.append(f"reference game types absent from the new build ({len(missing)}):")
    for name in missing[:60]:
        lines.append(f"  - {name}")
    lines.append("")

    added = sorted(
        name
        for name, dumped in new.items()
        if name not in old and not dumped.namespace and not dumped.parent
    )
    lines.append(f"new top-level game types not in the reference ({len(added)}):")
    for name in added[:60]:
        lines.append(f"  + {name}")
    lines.append("")

    for class_name in INTERESTING:
        dumped = new.get(class_name)
        if dumped is None:
            continue
        reference = old.get(class_name)
        lines.append(f"=== {class_name} ===")
        if reference is None:
            lines.append("  (not in the reference build)")
            continue
        field_names = matcher.field_names.get(class_name, {})
        old_offsets = {offset: name for offset, _t, name in reference.fields if name}
        new_offsets = {}
        for field in dumped.fields:
            if field.is_static:
                continue
            new_offsets[field.offset] = field
        recovered = {
            offset: field_names[offset] for offset in field_names if field_names[offset]
        }
        lines.append(
            f"  fields: reference {len(old_offsets)}, new {len(new_offsets)}, "
            f"names recovered {len(recovered)}"
        )
        for offset in sorted(new_offsets):
            field = new_offsets[offset]
            name = recovered.get(offset, "?")
            marker = "" if offset in old_offsets else " (new)"
            lines.append(f"    {offset:#06x} {canon.new(field.type):28s} {name}{marker}")
        method_names = matcher.method_names.get(class_name, [])
        named = sum(1 for name in method_names if name)
        lines.append(
            f"  methods: reference {len(reference.methods)}, new {len(dumped.methods)}, "
            f"names recovered {named}"
        )
        lines.append("")

    os.makedirs(args.out, exist_ok=True)
    report_path = os.path.join(args.out, "report.txt")
    with open(report_path, "w", encoding="utf-8") as handle:
        handle.write("\n".join(lines))
    print("\n".join(lines[:20]))
    print(f"...\nreport written to {report_path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
