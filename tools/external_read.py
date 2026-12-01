#!/usr/bin/env python3
"""Read game state from Phasmophobia from outside the process.

The game under Proton is an ordinary Linux process, so its memory is readable
through /proc/<pid>/mem and nothing has to be injected. Offsets come from the
generated SDK headers (src/game/types/Game/...), which are verified against the
installed build.

Resolving a managed object without the il2cpp API:
  1. take the address of the string "Network" in the mapped metadata (or find
     it by scanning),
  2. scan writable memory for an Il2CppClass whose `name` pointer equals that
     address,
  3. validate it: static_fields must be non-null and the object stored there
     must have klass == the candidate (self-consistency),
  4. static_fields[0] is Network.instance, then everything is plain fields.

Usage:
    tools/external_read.py                # one snapshot
    tools/external_read.py --watch        # update once a second
    tools/external_read.py --find Network # resolve a class by name
"""

from __future__ import annotations

import argparse
import os
import struct
import sys
import time

try:
    import numpy as np
except ImportError:  # pragma: no cover
    np = None

# --- offsets from the generated SDK -----------------------------------------
IL2CPP_CLASS_NAME = 0x10
IL2CPP_CLASS_STATIC_FIELDS = 0xB8

NETWORK_LOCAL_PLAYER = 0x28
NETWORK_PLAYER_LIST = 0x38
PLAYER_IS_DEAD = 0x28
PLAYER_IS_DYING = 0x29
PLAYER_CURRENT_ROOM = 0x48
ROOM_NAME = 0x80

LEVEL_CURRENT_GHOST = 0x40
LEVEL_CURRENT_GHOST_ROOM = 0x38
GHOST_AI_HUNTING = 0xF1
GHOST_AI_INFO = 0x38
# GhostInfo embeds the identity struct by value: type enum at +0x28, its twin
# override at +0x2C, the ghost's name string at +0x48 (0x28 + 0x20).
GHOST_IDENTITY = 0x28
GHOST_TYPE_PRIMARY = 0x00
GHOST_TYPE_SECONDARY = 0x04
GHOST_NAME = 0x20

IL2CPP_STRING_LENGTH = 0x10
IL2CPP_STRING_CHARS = 0x14


def find_pid() -> int:
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        try:
            with open(f"/proc/{entry}/comm", "r", encoding="utf-8", errors="ignore") as file:
                name = file.read().strip()
        except OSError:
            continue
        if name.startswith("Phasmophobia"):
            return int(entry)
    raise SystemExit("Phasmophobia is not running")


def regions(pid: int):
    with open(f"/proc/{pid}/maps", "r", encoding="utf-8", errors="ignore") as file:
        for line in file:
            parts = line.split()
            start, end = (int(x, 16) for x in parts[0].split("-"))
            perms = parts[1]
            path = parts[5] if len(parts) > 5 else ""
            offset = int(parts[2], 16)
            yield start, end, perms, offset, path


class Memory:
    def __init__(self, pid: int):
        self.pid = pid
        self.fd = os.open(f"/proc/{pid}/mem", os.O_RDONLY)

    def close(self) -> None:
        os.close(self.fd)

    def read(self, address: int, size: int) -> bytes:
        try:
            return os.pread(self.fd, size, address)
        except OSError:
            return b""

    def u64(self, address: int) -> int:
        data = self.read(address, 8)
        return struct.unpack("<Q", data)[0] if len(data) == 8 else 0

    def u32(self, address: int) -> int:
        data = self.read(address, 4)
        return struct.unpack("<I", data)[0] if len(data) == 4 else 0

    def u8(self, address: int) -> int:
        data = self.read(address, 1)
        return data[0] if data else 0

    def utf16(self, address: int, length: int) -> str:
        if length <= 0 or length > 4096:
            return ""
        data = self.read(address, length * 2)
        return data.decode("utf-16-le", errors="replace")


def name_addresses(memory: Memory, text: str) -> list[int]:
    """Every address holding `text` in the mapped metadata, then in the heap.

    The game maps global-metadata.dat read-only, and identifier strings appear
    there several times (type name, literals, attribute values). Which one a
    class uses is only known after the scan, so all of them are collected.
    """
    needle = text.encode() + b"\0"
    addresses: list[int] = []
    for start, end, _perms, offset, path in regions(memory.pid):
        if "global-metadata.dat" not in path:
            continue
        position = start
        while position < end:
            data = memory.read(position, min(8 * 1024 * 1024, end - position))
            if not data:
                break
            index = data.find(needle)
            while index >= 0:
                addresses.append(position + index)
                index = data.find(needle, index + 1)
            position += len(data)
    if addresses:
        return addresses

    # The metadata may be read into an anonymous buffer instead of mapped.
    for start, end, perms, _offset, _path in regions(memory.pid):
        if "w" not in perms:
            continue
        position = start
        while position < end:
            data = memory.read(position, min(32 * 1024 * 1024, end - position))
            if not data:
                break
            index = data.find(needle)
            while index >= 0:
                addresses.append(position + index)
                index = data.find(needle, index + 1)
            position += len(data)
        if addresses:
            return addresses
    return addresses


def scan_for_qword(memory: Memory, value: int, limit: int = 6 * 1024**3) -> list[int]:
    """Every 8-byte aligned word equal to `value` in writable memory."""
    hits: list[int] = []
    if np is None:
        raise SystemExit("numpy is required for the scan")
    scanned = 0
    chunk = 32 * 1024 * 1024
    for start, end, perms, _offset, _path in regions(memory.pid):
        if "w" not in perms:
            continue
        position = start
        while position < end and scanned < limit:
            size = min(chunk, end - position)
            data = memory.read(position, size)
            if not data:
                break
            usable = len(data) - (len(data) % 8)
            if usable:
                array = np.frombuffer(data[:usable], dtype=np.uint64)
                for index in np.flatnonzero(array == value):
                    hits.append(position + int(index) * 8)
            position += size
            scanned += size
    return hits


def scan_for_any_qword(memory: Memory, values: list[int],
                       limit: int = 8 * 1024**3) -> list[int]:
    """Every 8-byte aligned word equal to any value in `values`."""
    if np is None:
        raise SystemExit("numpy is required for the scan")
    wanted = np.array(sorted(set(values)), dtype=np.uint64)
    hits: list[int] = []
    scanned = 0
    chunk = 32 * 1024 * 1024
    for start, end, perms, _offset, _path in regions(memory.pid):
        if "w" not in perms:
            continue
        position = start
        while position < end and scanned < limit:
            size = min(chunk, end - position)
            data = memory.read(position, size)
            if not data:
                break
            usable = len(data) - (len(data) % 8)
            if usable:
                array = np.frombuffer(data[:usable], dtype=np.uint64)
                mask = np.isin(array, wanted)
                for index in np.flatnonzero(mask):
                    hits.append(position + int(index) * 8)
            position += size
            scanned += size
    return hits


def resolve_class(memory: Memory, name: str) -> tuple[int, int]:
    """Il2CppClass address and its static_fields for a class name."""
    addresses = name_addresses(memory, name)
    if not addresses:
        raise SystemExit(f'string "{name}" not found in the process')

    # An Il2CppClass starts 0x10 before its name field and stores itself in
    # static_fields[0] as the singleton, which is what makes the match certain:
    # any other string pointer hit fails the last check.
    for class_pointer in scan_for_any_qword(memory, addresses):
        klass = class_pointer - IL2CPP_CLASS_NAME
        static_fields = memory.u64(klass + IL2CPP_CLASS_STATIC_FIELDS)
        if static_fields == 0:
            continue
        instance = memory.u64(static_fields)
        if instance != 0 and memory.u64(instance) == klass:
            return klass, static_fields
    raise SystemExit(f'class "{name}" not found')


def scan_for_string(memory: Memory, text: str) -> int:
    """Scan writable memory for an ASCII string, for builds without the map."""
    pattern = text.encode() + b"\0"
    for start, end, perms, _offset, _path in regions(memory.pid):
        if "w" not in perms:
            continue
        position = start
        chunk = 32 * 1024 * 1024
        while position < end:
            data = memory.read(position, min(chunk, end - position))
            if not data:
                break
            index = data.find(pattern)
            if index >= 0:
                return position + index
            position += chunk
    return 0


GHOST_NAMES = [
    "Spirit", "Wraith", "Phantom", "Poltergeist", "Banshee", "Jinn", "Mare", "Revenant",
    "Shade", "Demon", "Yurei", "Oni", "Yokai", "Hantu", "Goryo", "Myling", "Onryo",
    "The Twins", "Raiju", "Obake", "Mimic", "Moroi", "Deogen", "Thaye", "None",
    "Gallu", "Dayan", "Obambo", "Kormos", "Aswang", "Deildegast",
]


def ghost_name(index: int) -> str:
    return GHOST_NAMES[index] if 0 <= index < len(GHOST_NAMES) else f"#{index}"


def ghost_of(memory: Memory, level_static_fields: int) -> str:
    """The ghost of the running contract, read from LevelController."""
    level = memory.u64(level_static_fields)
    if level == 0:
        return "no contract (LevelController is not alive)"
    ghost_ai = memory.u64(level + LEVEL_CURRENT_GHOST)
    if ghost_ai == 0:
        return "no ghost instance yet"
    info = memory.u64(ghost_ai + GHOST_AI_INFO)
    if info == 0:
        return "GhostAI has no GhostInfo yet"
    identity = info + GHOST_IDENTITY
    primary = memory.u32(identity + GHOST_TYPE_PRIMARY)
    secondary = memory.u32(identity + GHOST_TYPE_SECONDARY)
    name = string_value(memory, memory.u64(identity + GHOST_NAME))

    kind = ghost_name(primary)
    if secondary != primary:
        kind = f"{kind} / {ghost_name(secondary)}"
    if name:
        kind = f"{kind} ({name})"

    # The room the ghost currently occupies is tracked by LevelController, and
    # the hunting flag is a plain bool on GhostAI.
    room_pointer = memory.u64(level + LEVEL_CURRENT_GHOST_ROOM)
    if room_pointer != 0:
        room = string_value(memory, memory.u64(room_pointer + ROOM_NAME))
        if room:
            kind += f" in {room}"
    if memory.u8(ghost_ai + GHOST_AI_HUNTING) != 0:
        kind += ", HUNTING"
    return kind


def string_value(memory: Memory, pointer: int) -> str:
    if pointer == 0:
        return ""
    length = memory.u32(pointer + IL2CPP_STRING_LENGTH)
    return memory.utf16(pointer + IL2CPP_STRING_CHARS, length)


def snapshot(memory: Memory, static_fields: int = 0) -> dict:
    if static_fields == 0:
        _klass, static_fields = resolve_class(memory, "Network")
    network = memory.u64(static_fields)
    if network == 0:
        return {"state": "waiting for Network"}
    player = memory.u64(network + NETWORK_LOCAL_PLAYER)
    if player == 0:
        return {"state": "waiting for the local player"}
    room_pointer = memory.u64(player + PLAYER_CURRENT_ROOM)
    room = string_value(memory, memory.u64(room_pointer + ROOM_NAME)) if room_pointer else ""
    return {
        "state": "ok",
        "player": player,
        "dead": memory.u8(player + PLAYER_IS_DEAD),
        "dying": memory.u8(player + PLAYER_IS_DYING),
        "room": room,
        "network": network,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--watch", action="store_true", help="print once a second")
    parser.add_argument("--find", metavar="CLASS", help="resolve a class and print its address")
    parser.add_argument("--ghost", action="store_true", help="print the ghost of the contract")
    parser.add_argument("--pid", type=int, help="game pid (default: auto-detect)")
    args = parser.parse_args()

    pid = args.pid or find_pid()
    memory = Memory(pid)
    if not memory.read(0x10000, 1):
        # Reading the first page is expected to fail; the point is that the fd
        # is open. Any OSError at open time would have raised already.
        pass

    try:
        if args.ghost:
            _klass, level_static_fields = resolve_class(memory, "LevelController")
            print(ghost_of(memory, level_static_fields))
            return 0

        if args.find:
            klass, static_fields = resolve_class(memory, args.find)
            print(f"{args.find}: klass={klass:#x} static_fields={static_fields:#x}")
            return 0

        # Resolving the class costs a full memory scan (a few seconds); the
        # static field block does not move while the process lives, so it is
        # resolved once and every later snapshot is a handful of reads.
        _klass, static_fields = resolve_class(memory, "Network")
        print(f"Network: klass={_klass:#x} static_fields={static_fields:#x}")

        _, level_static_fields = resolve_class(memory, "LevelController")

        while True:
            info = snapshot(memory, static_fields)
            if info["state"] != "ok":
                print(info["state"])
            else:
                print(
                    f'player={info["player"]:#x} room={info["room"] or "<none>"} '
                    f'dead={info["dead"]} dying={info["dying"]} '
                    f'ghost={ghost_of(memory, level_static_fields)}'
                )
            if not args.watch:
                break
            time.sleep(1)
    finally:
        memory.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
