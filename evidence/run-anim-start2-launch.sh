#!/usr/bin/env bash
# animations-post-blur-verify, session B (run-anim-start2): startup with the
# owner's combined config ([animations] enabled=true AND [panel] blur=true) on
# the FIXED tree — the config whose broken-tree startup was the diagnosis's
# run5 (8/8 black probes, panel flashing with every shell restart). Startup
# probes 1-8 + settled fire from the instant the socket exists (the run2/run2b
# A/B established 2 black frames + one panel frame as the healthy pattern).
# The motion suite (open/close fade, workspace slide, tile reflow round-trips)
# is then driven through anim2-ctl.sh; teardown: run-anim-start2-finish.sh.
set -u
EV="$(cd "$(dirname "$0")" && pwd)/run-anim-start2"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CFG="$HOME/.config/lumen/config.toml"
mkdir -p "$EV"

bash "$(dirname "$0")/seat-precheck.sh" | tee "$EV/precheck.txt"

cp "$CFG" "$EV/config-BEFORE.toml"
sed -i 's/^enabled = false         # off: windows change at once/enabled = true          # on (the owner'"'"'s combination)/' "$CFG"
sed -i 's/^blur = false            # translucent over a blur of what is behind it (where the compositor/blur = true             # translucent over a blur of what is behind it (where the compositor/' "$CFG"
sed -i 's/^\[bindings\]/[bindings]\n"Super+F" = "window.fullscreen-toggle"/' "$CFG"
{ grep -n "^enabled = \|^\[animations\]" "$CFG" | head -2
  grep -n "^blur = \|^\[panel\]" "$CFG" | head -2
  grep -n "Super+F" "$CFG"; } > "$EV/config-edits.txt"

cd "$ROOT"
LUMEN_BUILD_DIR="$ROOT/build/test" setsid ./scripts/run-desktop.sh --join-seat-session \
  -t 900 --logs "$EV" -- \
  foot -o colors.background=ffffffff -o colors.foreground=000000ff \
    -e bash -c 'seq 1 400; sleep 9999' \
  > "$EV/driver.log" 2>&1 &
echo "launcher pid $!" > "$EV/launcher.pid"

# Startup probes from the instant the socket exists (poll 10 ms), like the
# diagnosis run2/run2b/run5 series: 8 consecutive shots + settled.
for _ in $(seq 1 3000); do [ -S /run/user/1000/lumen-0 ] && break; sleep 0.01; done
date -Is > "$EV/probe-times.txt"
i=1
while [ "$i" -le 8 ]; do
  WAYLAND_DISPLAY=lumen-0 timeout 4 grim -t ppm "$EV/startup-$i.ppm" 2>>"$EV/grim-err.log" \
    || echo "shot $i failed" >>"$EV/grim-err.log"
  date -Is >>"$EV/probe-times.txt"
  i=$((i + 1))
done
sleep 3
WAYLAND_DISPLAY=lumen-0 timeout 10 grim -t ppm "$EV/settled.ppm"
echo "settled probe done $(date -Is)" >>"$EV/probe-times.txt"
# Park the pointer before the motion suite.
sudo python3 -I "$ROOT/scripts/inject-input.py" --keyboard /dev/input/event3 \
  --pointer /dev/input/event16 --output 3200x1800 move 3100 1700 >/dev/null 2>&1
echo "session B up, startup series taken $(date -Is)"
