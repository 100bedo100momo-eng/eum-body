#!/usr/bin/env python3
"""Send eum-input packets to a running QEMU built with patch 0001.

Protocol: docs/12-qemu-input-protocol.md. The 24 byte layout below is the same
one as core/include/eum/ring.hpp and chardev/char-eum-input.c; this script is
the third implementation and exists so that somebody can test the QEMU side
without starting the whole EUM UI.

Examples
--------
    # single tap in the middle of the screen
    python scripts/eum-input-send.py --pipe '\\\\.\\pipe\\eum-input-main' --tap 0.5 0.5

    # drag from (0.2, 0.8) to (0.8, 0.2) in 40 steps
    python scripts/eum-input-send.py --pipe '\\\\.\\pipe\\eum-input-main' \\
        --drag 0.2 0.8 0.8 0.2 --steps 40

    # press KEY_ENTER (QKeyCode 28 in QEMU's qcode enum) -- see --list-keys
    python scripts/eum-input-send.py --pipe '\\\\.\\pipe\\eum-input-main' --key 28

    # on Linux against a FIFO: mkfifo /tmp/eum-input-main first
    python scripts/eum-input-send.py --pipe /tmp/eum-input-main --tap 0.5 0.5
"""
from __future__ import annotations

import argparse
import struct
import sys
import time

PACKET = struct.Struct("<qHBBHHff")
assert PACKET.size == 24, PACKET.size

TYPE_TOUCH, TYPE_KEY, TYPE_MODE, TYPE_HEARTBEAT = 0, 1, 2, 3
PHASE_DOWN, PHASE_MOVE, PHASE_UP, PHASE_CANCEL = 0, 1, 2, 3


def now_us() -> int:
    """Host timestamp in microseconds (QPC on Windows, monotonic elsewhere)."""
    return time.perf_counter_ns() // 1000


def packet(ptype: int, slot: int, phase: int, x: float = 0.0, y: float = 0.0,
           flags: int = 0, pressure: int = 0) -> bytes:
    """One 24 byte packet. x/y are normalised 0..1 floats."""
    x = min(max(float(x), 0.0), 1.0)
    y = min(max(float(y), 0.0), 1.0)
    return PACKET.pack(now_us(), ptype, slot & 0x0F, phase & 0x03,
                       pressure & 0xFFFF, flags & 0xFFFF, x, y)


def touch(slot: int, phase: int, x: float, y: float) -> bytes:
    return packet(TYPE_TOUCH, slot, phase, x, y)


def key(code: int, down: bool) -> bytes:
    return packet(TYPE_KEY, 0, PHASE_DOWN if down else 1, flags=code)


class Sink:
    def __init__(self, path: str):
        self.path = path
        self.fh = None

    def __enter__(self) -> "Sink":
        # Opening the server side blocks until QEMU has created and connected
        # the pipe; that is intentional (same as the real host).
        self.fh = open(self.path, "wb", buffering=0)
        return self

    def __exit__(self, *exc) -> None:
        if self.fh:
            self.fh.close()

    def write(self, data: bytes) -> None:
        assert self.fh is not None
        self.fh.write(data)


def cmd_tap(sink: Sink, args) -> None:
    sink.write(touch(args.slot, PHASE_DOWN, args.x, args.y))
    sink.write(touch(args.slot, PHASE_MOVE, args.x, args.y))
    time.sleep(args.hold_ms / 1000.0)
    sink.write(touch(args.slot, PHASE_UP, args.x, args.y))


def cmd_drag(sink: Sink, args) -> None:
    x0, y0, x1, y1 = args.x0, args.y0, args.x1, args.y1
    sink.write(touch(args.slot, PHASE_DOWN, x0, y0))
    for i in range(1, args.steps + 1):
        t = i / args.steps
        sink.write(touch(args.slot, PHASE_MOVE, x0 + (x1 - x0) * t,
                         y0 + (y1 - y0) * t))
        time.sleep(args.step_ms / 1000.0)
    sink.write(touch(args.slot, PHASE_UP, x1, y1))


def cmd_key(sink: Sink, args) -> None:
    sink.write(key(args.key, True))
    time.sleep(args.hold_ms / 1000.0)
    sink.write(key(args.key, False))


def cmd_heartbeat(sink: Sink, args) -> None:
    for _ in range(args.count):
        sink.write(packet(TYPE_HEARTBEAT, 0, 0))
        time.sleep(0.25)


KEYS = """
QKeyCode numbers most people need (full list: qapi/ui.json, KeyCode enum):
  1 esc      2 1      3 2     4 3      5 4     6 5     7 6     8 7     9 8
 10 9       11 0     12 minus 13 equal 14 backspace 15 tab
 16 q  17 w  18 e  19 r  20 t  21 y  22 u  23 i  24 o  25 p
 30 a  31 s  32 d  33 f  34 g  35 h  36 j  37 k  38 l
 44 z  45 x  46 c  47 v  48 b  49 n  50 m
 57 space  28 ret  96 kp-enter  42 shift  29 ctrl  56 alt  58 caps_lock
 103 up  108 down  105 left  106 right
""".strip()


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--pipe", required=False,
                    default=r"\\.\pipe\eum-input-main",
                    help=r"pipe path, e.g. \\.\pipe\eum-input-main (default)")
    ap.add_argument("--slot", type=int, default=0, help="touch slot 0..9")
    ap.add_argument("--hold-ms", type=int, default=60, help="tap/key hold time")
    ap.add_argument("--step-ms", type=int, default=8, help="delay between drag steps")
    ap.add_argument("--list-keys", action="store_true")

    sub = ap.add_subparsers(dest="cmd")
    tap = sub.add_parser("tap", help="touch down/move/up at one point")
    tap.add_argument("x", type=float)
    tap.add_argument("y", type=float)

    drag = sub.add_parser("drag", help="drag with a finger held down")
    for name in ("x0", "y0", "x1", "y1"):
        drag.add_argument(name, type=float)
    drag.add_argument("--steps", type=int, default=30)

    kp = sub.add_parser("key", help="press and release a QKeyCode")
    kp.add_argument("key", type=int)

    hb = sub.add_parser("heartbeat", help="send harmless keepalive packets")
    hb.add_argument("--count", type=int, default=8)

    # allow the --tap/--drag/--key/--heartbeat style used in the docs
    ap.add_argument("--tap", nargs=2, type=float, metavar=("X", "Y"))
    ap.add_argument("--drag", nargs=4, type=float, metavar=("X0", "Y0", "X1", "Y1"))
    ap.add_argument("--key", type=int)
    ap.add_argument("--heartbeat", action="store_true")

    args = ap.parse_args(argv)

    if args.list_keys:
        print(KEYS)
        return 0

    # normalise the two spellings into one command
    if args.cmd is None:
        if args.tap:
            args.cmd = "tap"
            args.x, args.y = args.tap
        elif args.drag:
            args.cmd = "drag"
            args.x0, args.y0, args.x1, args.y1 = args.drag
            args.steps = getattr(args, "steps", 30) or 30
        elif args.key is not None:
            args.cmd = "key"
        elif args.heartbeat:
            args.cmd = "heartbeat"
            args.count = 8
        else:
            ap.error("nothing to send: use tap/drag/key/heartbeat")

    handlers = {"tap": cmd_tap, "drag": cmd_drag, "key": cmd_key,
                "heartbeat": cmd_heartbeat}

    try:
        with Sink(args.pipe) as sink:
            handlers[args.cmd](sink, args)
    except FileNotFoundError:
        print(f"[error] pipe not found: {args.pipe}\n"
              f"        is QEMU running with -chardev eum-input,path={args.pipe} ?",
              file=sys.stderr)
        return 2
    except OSError as exc:
        print(f"[error] {args.pipe}: {exc}", file=sys.stderr)
        return 2

    print(f"sent {args.cmd} to {args.pipe}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
