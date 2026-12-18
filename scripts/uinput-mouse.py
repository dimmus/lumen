#!/usr/bin/env python3
"""Create a virtual absolute-pointer mouse on /dev/uinput and hold it open.

Notebook hosts have no absolute pointer to inject into (the touchpad is a multitouch
device: no hover, and libinput ignores bare ABS_X/Y on it), and some kernels ship
without the uinput module — where it exists, a virtual mouse is the clean target: a
separate node the smoke's watcher can tell apart from real hardware, an axis range in
output pixels (a 1:1 map), and buttons, relative motion (REL_X/REL_Y — a pointer
acceleration profile comes with it, so the mouse-configuration scenarios have a mouse
to configure) and the wheel on the same device.

    sudo python3 scripts/uinput-mouse.py --output 3200x1800 [--name 'Lumen Inject']

Prints one JSON line {"node": "/dev/input/eventN", "pid": N} once the device exists and
holds it open (closing the uinput fd destroys the device) until SIGTERM/SIGINT. Root:
the device is created with the caller's ownership, and logind ACLs it to the active
seat like any evdev node. The smoke scripts find the node by the device's name
(scripts/inject-devices.sh), so it needs no passing on; by hand it is inject-input.py's
--pointer and --relative (relative motion and REL_WHEEL ride on it).
"""
import argparse
import fcntl
import json
import os
import signal
import struct
import sys
import time

EV_SYN, EV_KEY, EV_REL, EV_ABS = 0x00, 0x01, 0x02, 0x03
REL_X, REL_Y = 0x00, 0x01
REL_WHEEL = 0x08
ABS_X, ABS_Y = 0x00, 0x01
BTN_LEFT, BTN_RIGHT, BTN_MIDDLE = 0x110, 0x111, 0x112

BUS_USB = 0x03


def _iow(nr: int) -> int:
    return (1 << 30) | (4 << 16) | (ord("U") << 8) | nr


def _ior(nr: int, size: int) -> int:
    return (2 << 30) | (size << 16) | (ord("U") << 8) | nr


UI_DEV_CREATE = 0x5501
UI_SET_EVBIT = _iow(100)
UI_SET_KEYBIT = _iow(101)
UI_SET_RELBIT = _iow(102)
UI_SET_ABSBIT = _iow(103)
# linux/uinput.h: _IOC(_IOC_READ, 'U', 44, len) — nr 44 (no 'U' 60 exists), and len is the
# width of the buffer passed with it: 64, as in _sysname.
UI_GET_SYSNAME = _ior(44, 64)

# struct uinput_user_dev: char name[80]; uinput_id {u16 bustype, vendor, product, version};
# u32 ff_effects_max; s32 absmax[64], absmin[64], absfuzz[64], absflat[64].
UINPUT_USER_DEV = struct.Struct("80sHHHHi" + "64i" * 4)
UINPUT_SETUP = struct.Struct("80sHHHHi" + "64i" * 4)  # same layout via UI_DEV_SETUP's struct


def _sysname(fd: int) -> str:
    """The sysfs inputNN name of the device fd holds; "" where the kernel lacks the ioctl."""
    buf = bytearray(64)  # UI_GET_SYSNAME's width: the kernel writes up to that many bytes
    try:
        fcntl.ioctl(fd, UI_GET_SYSNAME, buf, True)
    except OSError:
        return ""
    return buf.split(b"\0", 1)[0].decode()


def _event_nodes(sysfs: str, dev: str) -> list:
    """The eventNN children of one sysfs input device, lowest number first."""
    try:
        entries = os.listdir(f"{sysfs}/{dev}")
    except OSError:
        return []
    return sorted((e for e in entries if e.startswith("event") and e[5:].isdigit()),
                  key=lambda e: int(e[5:]))


def _events_by_name(sysfs: str, name: str) -> list:
    """The eventNN nodes of every sysfs input device carrying name, lowest number first."""
    events = []
    for d in os.listdir(sysfs):
        try:
            with open(f"{sysfs}/{d}/name") as f:
                if f.read().strip() == name:
                    events += _event_nodes(sysfs, d)
        except OSError:
            continue
    return sorted(events, key=lambda e: int(e[5:]))


def evdev_node(sysname: str, name: str, sysfs: str = "/sys/class/input",
               timeout: float = 5.0) -> str:
    """The evdev node of the device just created; "" when none appears within timeout.

    UI_GET_SYSNAME names the sysfs inputNN device; the evdev node is its eventNN child,
    which can lag UI_DEV_CREATE by a moment, so that is what is waited for. Without a
    sysname (a kernel that lacks the ioctl) the device is found by its name instead: the
    highest-numbered eventNN under the sysfs input devices carrying it.
    """
    deadline = time.monotonic() + timeout
    while True:
        events = _event_nodes(sysfs, sysname) if sysname else _events_by_name(sysfs, name)
        if events:
            return f"/dev/input/{events[-1]}"
        if time.monotonic() >= deadline:
            return ""
        time.sleep(0.05)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--output", required=True, metavar="WxH",
                    help="the output size in pixels; the axes span exactly it (a 1:1 map)")
    ap.add_argument("--name", default="Lumen Inject Mouse")
    args = ap.parse_args()
    try:
        w, h = (int(v) for v in args.output.lower().split("x", 1))
    except ValueError:
        sys.exit("uinput-mouse: --output wants WxH")
    if w <= 0 or h <= 0:
        sys.exit("uinput-mouse: a positive output size")

    try:
        fd = os.open("/dev/uinput", os.O_RDWR | os.O_CLOEXEC)
    except OSError as e:
        sys.exit(f"uinput-mouse: cannot open /dev/uinput ({e}); the kernel needs the "
                 f"uinput module (modprobe uinput)")

    for evtype in (EV_SYN, EV_KEY, EV_REL, EV_ABS):
        fcntl.ioctl(fd, UI_SET_EVBIT, evtype)
    for btn in (BTN_LEFT, BTN_RIGHT, BTN_MIDDLE):
        fcntl.ioctl(fd, UI_SET_KEYBIT, btn)
    # REL_X/REL_Y beside the absolute axes: `inject-input.py rel` needs a node that takes
    # relative motion (pointer lock and confinement, the acceleration profile), and
    # libinput gives a device an acceleration config only when it has them.
    for rel in (REL_X, REL_Y, REL_WHEEL):
        fcntl.ioctl(fd, UI_SET_RELBIT, rel)
    for axis in (ABS_X, ABS_Y):
        fcntl.ioctl(fd, UI_SET_ABSBIT, axis)

    name = args.name.encode()[:79]
    axes_max = [0] * 64
    axes_min = [0] * 64
    axes_max[ABS_X], axes_max[ABS_Y] = w - 1, h - 1
    dev = UINPUT_USER_DEV.pack(
        name.ljust(80, b"\0"), BUS_USB, 0x6E75, 0x1FAB, 1, 0,
        *axes_max, *axes_min, *[0] * 64, *[0] * 64)
    os.write(fd, dev)
    fcntl.ioctl(fd, UI_DEV_CREATE)

    # The evdev node: UI_GET_SYSNAME names the sysfs device and its eventNN child is the
    # node; a kernel without the ioctl finds the device by its name instead.
    node = evdev_node(_sysname(fd), args.name)
    if not node:
        sys.exit("uinput-mouse: the device was created but its node did not appear")

    sys.stdout.write(json.dumps({"node": node, "pid": os.getpid()}) + "\n")
    sys.stdout.flush()

    stop = {"go": True}

    def quit(sig, frame):
        stop["go"] = False

    signal.signal(signal.SIGTERM, quit)
    signal.signal(signal.SIGINT, quit)
    while stop["go"]:
        time.sleep(0.2)
    os.close(fd)
    return 0


if __name__ == "__main__":
    sys.exit(main())
