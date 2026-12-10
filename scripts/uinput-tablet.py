#!/usr/bin/env python3
"""Create a virtual drawing tablet (pen + pad) on /dev/uinput and hold it open.

The notebook seat has no tablet to drive tablet-v2 evidence with, so a virtual one is
the clean target: separate nodes the seat's watcher can tell apart from real hardware,
axis ranges in output pixels (the same convention as uinput-mouse.py — pass the
compositor's logical size, and a value written is the pixel aimed at), and pen + pad on
two devices that libinput classifies as a tablet and a tablet pad.

    sudo python3 scripts/uinput-tablet.py --output 3200x1800 [--target XxY]

Prints one JSON line {"pen": "/dev/input/eventN", "pad": "/dev/input/eventM", "pid": N}
once the devices exist and holds them open (closing a uinput fd destroys its device)
until SIGTERM/SIGINT. Root: the devices are created with the caller's ownership, and a
temporary udev rule is installed for their lifetime (see below).

A bounded pen+pad event sequence fires on SIGUSR1 (repeatable): the pen enters
proximity over --target (default the output centre — a first window of the smokes sits
there), hovers in (distance axis), moves, tip down, pressure+tilt while down, tip up,
barrel button, eraser swap, proximity out; the pad presses two buttons, rolls the ring,
swipes the strip, then lifts the finger. Every group ends in one SYN_REPORT, the same
frame discipline the wire serves. "sequence done" lands on stdout when it finishes.

Capabilities are chosen to look like a Wacom pen + ExpressKey pad to libinput and udev's
input_id: the pen has ABS_X/Y + ABS_PRESSURE + ABS_DISTANCE + ABS_TILT_X/Y,
BTN_TOOL_PEN/RUBBER + BTN_TOUCH + BTN_STYLUS/STYLUS2, and reports a serial via
MSC_SERIAL; the pad has BTN_0..5, ABS_WHEEL (the ring), ABS_RX (the strip) and ABS_MISC
(the finger-up terminator the kernel's wacom driver sends). Axis resolution goes through
UI_ABS_SETUP — libinput refuses a tablet whose axes carry none, and the legacy
uinput_user_dev arrays cannot set it.

Not producible by this rig, decided against libinput 1.32's sources and reported in the
tablet tasks' evidence instead of silently omitted: pad mode switching (mode groups and
toggle buttons come from libwacom device data, which a virtual device has none of —
evdev-tablet-pad-leds.c), and tool wheel/slider (wheel is copied only to mouse/lens
tools, slider to the airbrush — tool types this pen models no hardware code for; the
strip, by contrast, IS producible and the pad carries it). The pen's MSC_SERIAL carries
the tool serial (0x1234 for the pen proximity, 0x5678 for the eraser swap), so libinput
sees two unique tools rather than anonymous type-keyed ones — and the wire (which sends
hardware_serial when a tool's serial is non-zero) delivers it to clients.
"""
import argparse
import fcntl
import json
import os
import signal
import struct
import subprocess
import sys
import time

EV_SYN, EV_KEY, EV_ABS, EV_MSC = 0x00, 0x01, 0x03, 0x04
SYN_REPORT = 0
MSC_SERIAL = 0x00  # linux/input-event-codes.h: MSC_SERIAL 0x00 (MSC_SCAN is 0x04 —
                   # events on that code are the key-map scans libinput ignores)
ABS_X, ABS_Y = 0x00, 0x01
ABS_RX = 0x03
ABS_WHEEL = 0x08
ABS_PRESSURE = 0x18
ABS_DISTANCE = 0x19
ABS_TILT_X, ABS_TILT_Y = 0x1A, 0x1B
ABS_MISC = 0x28
BTN_TOOL_PEN = 0x140
BTN_TOOL_RUBBER = 0x141
BTN_STYLUS = 0x14B
BTN_STYLUS2 = 0x14C
BTN_TOUCH = 0x14A
BTN_0, BTN_3, BTN_5 = 0x100, 0x103, 0x105

BUS_USB = 0x03

RULE_PATH = "/etc/udev/rules.d/71-lumen-inject-tablet.rules"
# The device names are fixed, not configurable (there is deliberately no --name-* flag):
# this rule is a fixed-content root-written file whose ATTRS{name} matches exactly the
# two names below — a custom device name could only end in the classification refusal a
# few seconds later.
RULE = """\
# Managed by scripts/uinput-tablet.py while its holder runs: classify the two virtual
# devices as a tablet and a tablet pad (udev's input_id would call the pen pair a
# joystick otherwise, and libinput follows that tag). Removed when the holder exits.
SUBSYSTEM=="input", ATTRS{name}=="Lumen Inject Tablet", ENV{ID_INPUT_TABLET}="1", ENV{ID_INPUT_JOYSTICK}="0", ENV{ID_INPUT}="1"
SUBSYSTEM=="input", ATTRS{name}=="Lumen Inject Pad", ENV{ID_INPUT_TABLET_PAD}="1", ENV{ID_INPUT_JOYSTICK}="0", ENV{ID_INPUT}="1"
"""


def _iow(nr: int, size: int) -> int:
    return (1 << 30) | (size << 16) | (ord("U") << 8) | nr


def _ior(nr: int, size: int) -> int:
    return (2 << 30) | (size << 16) | (ord("U") << 8) | nr


UI_SET_EVBIT = _iow(100, 4)
UI_SET_KEYBIT = _iow(101, 4)
UI_SET_ABSBIT = _iow(103, 4)
UI_SET_MSCBIT = _iow(104, 4)
# struct uinput_abs_setup: u16 code; struct uinput_abs_setup's absinfo {s32 value, minimum,
# maximum, fuzz, flat, resolution}.
UI_ABS_SETUP = _iow(4, 28)
UI_DEV_CREATE = 0x5501
UI_DEV_DESTROY = 0x5502
UI_GET_SYSNAME = _ior(44, 64)

# struct uinput_user_dev: char name[80]; uinput_id {u16 bustype, vendor, product, version};
# u32 ff_effects_max; s32 absmax[64], absmin[64], absfuzz[64], absflat[64].
UINPUT_USER_DEV = struct.Struct("80sHHHHi" + "64i" * 4)
ABS_SETUP = struct.Struct("Hxxiiiiii")  # code, value, min, max, fuzz, flat, resolution
INPUT_EVENT = struct.Struct("qqHHi")  # timeval, type, code, value


def create(name: str, vendor: int, product: int, keys, absaxes, serial: bool):
    try:
        fd = os.open("/dev/uinput", os.O_RDWR | os.O_CLOEXEC)
    except OSError as e:
        sys.exit(f"uinput-tablet: cannot open /dev/uinput ({e}); the kernel needs the "
                 f"uinput module (modprobe uinput)")
    for evtype in (EV_SYN, EV_KEY, EV_ABS, EV_MSC):
        fcntl.ioctl(fd, UI_SET_EVBIT, evtype)
    for key in keys:
        fcntl.ioctl(fd, UI_SET_KEYBIT, key)
    if serial:
        fcntl.ioctl(fd, UI_SET_MSCBIT, MSC_SERIAL)
    axes_max = [0] * 64
    axes_min = [0] * 64
    for axis, (mn, mx, res) in absaxes.items():
        fcntl.ioctl(fd, UI_SET_ABSBIT, axis)
        fcntl.ioctl(fd, UI_ABS_SETUP, ABS_SETUP.pack(axis, 0, mn, mx, 0, 0, res))
        axes_min[axis], axes_max[axis] = mn, mx
    dev = UINPUT_USER_DEV.pack(
        name.encode()[:79].ljust(80, b"\0"), BUS_USB, vendor, product, 1, 0,
        *axes_max, *axes_min, *[0] * 64, *[0] * 64)
    os.write(fd, dev)
    fcntl.ioctl(fd, UI_DEV_CREATE)

    buf = bytearray(64)
    try:
        fcntl.ioctl(fd, UI_GET_SYSNAME, buf, True)
        sysname = buf.split(b"\0", 1)[0].decode()  # the sysfs inputNN name
    except OSError:
        sysname = ""
        deadline = time.monotonic() + 5.0
        while time.monotonic() < deadline and not sysname:
            for d in os.listdir("/sys/class/input"):
                try:
                    with open(f"/sys/class/input/{d}/name") as f:
                        if f.read().strip() == name:
                            sysname = d
                            break
                except OSError:
                    continue
                time.sleep(0.05)
    if not sysname:
        sys.exit(f"uinput-tablet: {name} created but its node did not appear")
    # UI_GET_SYSNAME names the sysfs inputNN device; the evdev node the seat watches is
    # its eventNN child (the t1 rig's JSON printed inputNN and every consumer had to
    # resolve it again — hand the real node out).
    deadline = time.monotonic() + 5.0
    while time.monotonic() < deadline:
        events = [e for e in os.listdir(f"/sys/class/input/{sysname}")
                  if e.startswith("event")]
        if events:
            return fd, f"/dev/input/{events[-1]}"
        time.sleep(0.05)
    sys.exit(f"uinput-tablet: {name} created but its evdev node did not appear")


class Dev:
    """One uinput device: typed event writes, each caller group ending in one syn()."""

    def __init__(self, fd):
        self.fd = fd

    def ev(self, t, c, v):
        os.write(self.fd, INPUT_EVENT.pack(0, 0, t, c, v))

    def syn(self):
        os.write(self.fd, INPUT_EVENT.pack(0, 0, EV_SYN, SYN_REPORT, 0))


class Rig:
    """The pen + pad pair and the bounded sequence the SIGUSR1 handler fires."""

    def __init__(self, pen: Dev, pad: Dev, target_x: int, target_y: int):
        self.pen = pen
        self.pad = pad
        self.x = target_x
        self.y = target_y

    def pen_proximity(self, tool, serial, x, y, distance):
        p = self.pen
        p.ev(EV_MSC, MSC_SERIAL, serial)
        p.ev(EV_KEY, tool, 1)
        p.ev(EV_ABS, ABS_X, x)
        p.ev(EV_ABS, ABS_Y, y)
        p.ev(EV_ABS, ABS_DISTANCE, distance)
        p.syn()

    def pen_move(self, x, y, pressure=None, distance=0, tilt=None):
        p = self.pen
        p.ev(EV_ABS, ABS_X, x)
        p.ev(EV_ABS, ABS_Y, y)
        if pressure is not None:
            p.ev(EV_ABS, ABS_PRESSURE, pressure)
        p.ev(EV_ABS, ABS_DISTANCE, distance)
        if tilt is not None:
            tx, ty = tilt
            p.ev(EV_ABS, ABS_TILT_X, tx)
            p.ev(EV_ABS, ABS_TILT_Y, ty)
        p.syn()

    def run_sequence(self):
        cx, cy = self.x, self.y
        p, pad = self.pen, self.pad
        # Pen hovers in over the target, moves, contacts, draws with pressure+tilt,
        # lifts, barrel button, eraser swap, out. The orbit stays within ±150x/±100y of
        # the target so a centred smoke window holds the whole sequence in its surface
        # (the pointer focus the latch follows — an event off the window re-latches
        # nothing and its report goes nowhere). Distance rides the hover reports and
        # drops to 0 in contact (libinput keeps pressure and distance exclusive). The
        # leading out-of-proximity report makes the sequence idempotent for a re-fire.
        p.ev(EV_KEY, BTN_TOOL_PEN, 0)
        p.syn()
        self.pen_proximity(BTN_TOOL_PEN, 0x1234, cx - 150, cy - 50, 20)
        time.sleep(0.04)
        self.pen_move(cx - 100, cy - 33, distance=14)
        time.sleep(0.04)
        self.pen_move(cx - 50, cy - 17, distance=10)
        time.sleep(0.04)
        self.pen_move(cx, cy, distance=8)
        time.sleep(0.04)
        p.ev(EV_KEY, BTN_TOUCH, 1)
        p.ev(EV_ABS, ABS_PRESSURE, 200)
        p.ev(EV_ABS, ABS_DISTANCE, 0)
        p.syn()
        time.sleep(0.04)
        self.pen_move(cx + 60, cy + 50, pressure=600, tilt=(20, -10))
        time.sleep(0.04)
        self.pen_move(cx + 120, cy + 80, pressure=1000, tilt=(22, -12))
        time.sleep(0.04)
        p.ev(EV_KEY, BTN_TOUCH, 0)
        p.ev(EV_ABS, ABS_PRESSURE, 0)
        p.ev(EV_ABS, ABS_DISTANCE, 12)
        p.syn()
        time.sleep(0.04)
        p.ev(EV_KEY, BTN_STYLUS, 1)
        p.syn()
        time.sleep(0.04)
        p.ev(EV_KEY, BTN_STYLUS, 0)
        p.syn()
        time.sleep(0.04)
        p.ev(EV_KEY, BTN_TOOL_PEN, 0)
        p.syn()
        time.sleep(0.04)
        self.pen_proximity(BTN_TOOL_RUBBER, 0x5678, cx - 40, cy - 40, 16)
        time.sleep(0.04)
        self.pen_move(cx - 10, cy - 20, distance=10)
        time.sleep(0.04)
        p.ev(EV_KEY, BTN_TOUCH, 1)
        p.ev(EV_ABS, ABS_PRESSURE, 400)
        p.ev(EV_ABS, ABS_DISTANCE, 0)
        p.syn()
        time.sleep(0.04)
        p.ev(EV_KEY, BTN_TOUCH, 0)
        p.ev(EV_ABS, ABS_PRESSURE, 0)
        p.ev(EV_ABS, ABS_DISTANCE, 14)
        p.syn()
        time.sleep(0.04)
        p.ev(EV_KEY, BTN_TOOL_RUBBER, 0)
        p.syn()
        time.sleep(0.04)
        # Pad: the mode-switch-class button first (BTN_0 is the button a real pad's
        # topology would designate as the toggle; libinput cannot designate it here —
        # see the header), then a plain one, ring and strip swipes, finger up.
        pad.ev(EV_ABS, ABS_MISC, 15)
        pad.syn()
        time.sleep(0.04)
        pad.ev(EV_KEY, BTN_0, 1)
        pad.syn()
        time.sleep(0.04)
        pad.ev(EV_KEY, BTN_0, 0)
        pad.syn()
        time.sleep(0.04)
        pad.ev(EV_KEY, BTN_3, 1)
        pad.syn()
        time.sleep(0.04)
        pad.ev(EV_KEY, BTN_3, 0)
        pad.syn()
        time.sleep(0.04)
        for w in (256, 512, 768):
            pad.ev(EV_ABS, ABS_WHEEL, w)
            pad.syn()
            time.sleep(0.04)
        for s in (256, 512, 768):
            pad.ev(EV_ABS, ABS_RX, s)
            pad.syn()
            time.sleep(0.04)
        # Finger up: the kernel's wacom driver sends the ABS_MISC 0 terminator riding
        # the axis frame, and libinput notifies the -1 finger-up position only for an
        # axis whose changed bit is set in that same frame — and the input core drops
        # a second ABS_MISC 0 (duplicate value), so BOTH axis changes ride the ONE
        # terminator frame and the ring and strip stop together.
        pad.ev(EV_ABS, ABS_MISC, 0)
        pad.ev(EV_ABS, ABS_WHEEL, 900)
        pad.ev(EV_ABS, ABS_RX, 900)
        pad.syn()
        sys.stdout.write("sequence done\n")
        sys.stdout.flush()


def udev_rule_install():
    with open(RULE_PATH, "w") as f:
        f.write(RULE)
    subprocess.run(["udevadm", "control", "--reload"], check=False,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def udev_rule_remove():
    try:
        os.remove(RULE_PATH)
    except OSError:
        return
    subprocess.run(["udevadm", "control", "--reload"], check=False,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def classification(node: str, want: str) -> bool:
    deadline = time.monotonic() + 5.0
    while time.monotonic() < deadline:
        info = subprocess.run(["udevadm", "info", "-q", "property", "-n", node],
                              check=False, capture_output=True, text=True)
        props = dict(
            kv.split("=", 1) for kv in info.stdout.splitlines() if "=" in kv)
        if props.get("ID_INPUT") == "1" and props.get(want) == "1":
            return True
        # Properties normally apply with the add uevent (the rule is installed before
        # the devices are created); a late-processed queue gets one re-trigger of the
        # node's own sysfs path. --name-match wants the sysfs name, not the devnode.
        path = subprocess.run(["udevadm", "info", "-q", "path", "-n", node],
                              check=False, capture_output=True, text=True).stdout.strip()
        if path:
            subprocess.run(["udevadm", "trigger", "--sysname-match", path, "--settle"],
                           check=False, stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL)
        time.sleep(0.2)
    return False


def main() -> int:
    if os.getuid() != 0:
        sys.exit("uinput-tablet: needs root (/dev/uinput and the udev rule)")
    ap = argparse.ArgumentParser()
    ap.add_argument("--output", required=True, metavar="WxH",
                    help="the compositor's logical size; the pen axes span exactly it "
                         "(the 1:1 map — LUMEN_SMOKE_SCALE=1 makes logical pixels)")
    ap.add_argument("--target", metavar="XxY",
                    help="where the sequence's pen points, in output pixels "
                         "(default the output centre)")
    args = ap.parse_args()
    try:
        w, h = (int(v) for v in args.output.lower().split("x", 1))
    except ValueError:
        sys.exit("uinput-tablet: --output wants WxH")
    if w <= 0 or h <= 0:
        sys.exit("uinput-tablet: a positive output size")
    tx, ty = w // 2, h // 2
    if args.target:
        try:
            tx, ty = (int(v) for v in args.target.lower().split("x", 1))
        except ValueError:
            sys.exit("uinput-tablet: --target wants XxY")

    # A plausible units-per-mm for the pen box; libinput only checks presence, but a
    # value honest for a ~300x200mm panel keeps sysfs sane.
    res_x, res_y = max(1, round(w / 300)), max(1, round(h / 200))
    try:
        udev_rule_install()
    except OSError as e:
        sys.exit(f"uinput-tablet: cannot install {RULE_PATH} ({e}); libinput would "
                 f"classify the devices as joysticks without it")
    created = []
    try:
        pen_fd, pen_node = create(
            "Lumen Inject Tablet", 0x6E75, 0x0FAB,
            [BTN_TOOL_PEN, BTN_TOOL_RUBBER, BTN_TOUCH, BTN_STYLUS, BTN_STYLUS2],
            {ABS_X: (0, w - 1, res_x), ABS_Y: (0, h - 1, res_y),
             ABS_PRESSURE: (0, 2047, 0), ABS_DISTANCE: (0, 31, 0),
             ABS_TILT_X: (-64, 64, 0), ABS_TILT_Y: (-64, 64, 0)},
            serial=True)
        created.append(pen_fd)
        pad_fd, pad_node = create(
            "Lumen Inject Pad", 0x6E75, 0x0FAC,
            list(range(BTN_0, BTN_5 + 1)),
            {ABS_WHEEL: (0, 1023, 0), ABS_RX: (0, 1023, 0), ABS_MISC: (0, 255, 0)},
            serial=False)
        created.append(pad_fd)
    except Exception:
        # A half-created rig must not leak its uinput devices (closing the fd is what
        # destroys one) — the pre-flight's stale input34 taught that.
        for fd in created:
            try:
                fcntl.ioctl(fd, UI_DEV_DESTROY)
            except OSError:
                pass
            os.close(fd)
        udev_rule_remove()
        raise

    for node, want in ((pen_node, "ID_INPUT_TABLET"), (pad_node, "ID_INPUT_TABLET_PAD")):
        if not classification(node, want):
            udev_rule_remove()
            sys.exit(f"uinput-tablet: {node} did not classify as {want}; libinput "
                     f"would not see a tablet — refusing so no wrong evidence is made")

    sys.stdout.write(json.dumps({"pen": pen_node, "pad": pad_node,
                                 "pid": os.getpid()}) + "\n")
    sys.stdout.flush()

    rig = Rig(Dev(pen_fd), Dev(pad_fd), tx, ty)
    stop = {"go": True}
    firing = {"busy": False}

    def quit(sig, frame):
        stop["go"] = False

    def fire(sig, frame):
        # Python runs signal handlers between bytecodes, so a SIGUSR1 arriving while a
        # sequence is still executing re-enters run_sequence and interleaves two
        # sequences' event groups on one fd — the one-SYN_REPORT-per-group frame
        # discipline (and the idempotent leading out-of-proximity report) would break.
        # Re-fires during a sequence are dropped.
        if firing["busy"]:
            return
        # A sequence bug must not kill the holder (its exit is what removes the udev
        # rule and the devices) — report and keep serving.
        firing["busy"] = True
        try:
            rig.run_sequence()
        except Exception as e:
            sys.stdout.write(f"sequence failed: {e!r}\n")
            sys.stdout.flush()
        finally:
            firing["busy"] = False

    signal.signal(signal.SIGTERM, quit)
    signal.signal(signal.SIGINT, quit)
    signal.signal(signal.SIGUSR1, fire)
    while stop["go"]:
        time.sleep(0.2)
    fcntl.ioctl(pen_fd, UI_DEV_DESTROY)
    fcntl.ioctl(pad_fd, UI_DEV_DESTROY)
    os.close(pen_fd)
    os.close(pad_fd)
    udev_rule_remove()
    return 0


if __name__ == "__main__":
    sys.exit(main())
