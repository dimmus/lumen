#!/usr/bin/env bash
# animations-post-blur-verify, session B2 (run-anim-b2): the close-fade
# reproduction check + blur on/off A/B + the workspace-slide and tile-reflow
# round-trips that session B's time limit cut off. Same combined config at
# start (animations=true, blur=true). Driven interactively via anim2-ctl.sh;
# teardown: run-anim-start2-finish.sh with EV=run-anim-b2.
set -u
EV="$(cd "$(dirname "$0")" && pwd)/run-anim-b2"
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
  -t 1200 --logs "$EV" -- \
  foot -o colors.background=ffffffff -o colors.foreground=000000ff \
    -e bash -c 'seq 1 400; sleep 9999' \
  > "$EV/driver.log" 2>&1 &
echo "launcher pid $!" > "$EV/launcher.pid"

for _ in $(seq 1 3000); do [ -S /run/user/1000/lumen-0 ] && break; sleep 0.01; done
for _ in $(seq 1 600); do grep -q "shell.panel: configure" "$EV/shell.log" 2>/dev/null && break; sleep 0.1; done
sleep 3
date -Is > "$EV/probe-times.txt"
sudo python3 -I "$ROOT/scripts/inject-input.py" --keyboard /dev/input/event3 \
  --pointer /dev/input/event16 --output 3200x1800 move 3100 1700 >/dev/null 2>&1
echo "session B2 up $(date -Is)"
