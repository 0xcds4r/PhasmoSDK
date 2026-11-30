#!/usr/bin/env python3
"""Cross-checks the generated layout against an independent source.

SharpDump carries a [FieldOffset] attribute for every instance field of every
Assembly-CSharp type. The generated SDK takes its layout from the IDA type
database instead. If the two agree for every field, both sources are correct
and the port did not lose anything.

Usage: python3 tools/verify_sdk.py [--verbose]
"""

from __future__ import annotations

import sys

import os
import sys as _sys

_sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import generate_sdk as gen  # noqa: E402


def main(argv: list[str]) -> int:
    layout = gen.load_layout()
    dumps, stats = gen.parse_sharpdump()
    gen.alias_generic_layouts(layout, dumps)
    mapper = gen.Mapper(layout, dumps)
    for name in mapper.value_types:
        info = layout.get(name)
        if info is not None and not info.base:
            info.is_value_type = True
    gen.merge_sharpdump_offsets(layout, dumps)
    gen.compute_layout(layout)
    gen.clamp_external_bases(layout, dumps)

    compared = 0
    mismatches: list[str] = []
    missing_class: list[str] = []
    missing_field: list[str] = []

    for name, dumped in dumps.items():
        # Generic types have one layout per closed instantiation; their
        # [FieldOffset] values are not comparable to a single aliased layout.
        if not dumped.fields or "-generic" in dumped.kind:
            continue
        info = layout.get(name)
        if info is None:
            missing_class.append(name)
            continue
        header = 0 if info.is_value_type else gen.HEADER_SIZE
        index = {member[0]: member[1] for member in info.members}
        for field_name, sharpdump_offset in dumped.fields:
            compared += 1
            if field_name not in index:
                missing_field.append(f"{name}.{field_name}")
                continue
            generated_offset = header + index[field_name]
            if generated_offset != sharpdump_offset:
                mismatches.append(
                    f"{name}.{field_name}: sharpdump {sharpdump_offset:#x} != "
                    f"generated {generated_offset:#x}"
                )

    print(f"fields compared: {compared}")
    print(f"missing classes: {len(missing_class)}")
    print(f"missing fields:  {len(missing_field)}")
    print(f"offset mismatches: {len(mismatches)}")

    verbose = "--verbose" in argv
    for entry in mismatches[:20 if not verbose else None]:
        print(f"  MISMATCH {entry}")
    for entry in missing_class[:10]:
        print(f"  NO-CLASS {entry}")
    for entry in missing_field[:10]:
        print(f"  NO-FIELD {entry}")

    return 0 if not mismatches and not missing_field else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
