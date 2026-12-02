#!/usr/bin/env python3
"""Watch the player's LocalJournalController booleans (journal open flag)."""
import sys
import time

sys.path.insert(0, "tools")
import external_read as er

NETWORK_LOCAL_PLAYER_CONTROLLER = 0x30
LOCAL_PLAYER_JOURNAL = 0x28
JOURNAL_FLAGS = (0x38, 0x39)


def main() -> int:
    pid = er.find_pid()
    memory = er.Memory(pid)
    _, network_static = er.resolve_class(memory, "Network")
    print("network statics", hex(network_static))
    last = None
    while True:
        instance = memory.u64(network_static)
        local_player = memory.u64(instance + NETWORK_LOCAL_PLAYER_CONTROLLER) if instance else 0
        journal = memory.u64(local_player + LOCAL_PLAYER_JOURNAL) if local_player else 0
        flags = tuple(int(memory.u8(journal + off)) for off in JOURNAL_FLAGS) if journal else ()
        if flags != last:
            print(f"local_player={local_player:#x} journal={journal:#x} flags={flags}", flush=True)
            last = flags
        time.sleep(0.05)


if __name__ == "__main__":
    raise SystemExit(main())
