#!/usr/bin/env bash
# animations-post-blur-verify, session B3 (run-anim-b3-bluroff): the clean
# blur-off control for the close-fade stale-window reproduction — the diagnosis
# run1b protocol on THIS tree: [animations] enabled=true, [panel] blur=false
# from the start, open+close round-trip. Teardown: run-anim-start2-finish.sh
# (writes into run-anim-start2/ — move artifacts to this dir afterwards).
set -u
EV="$(cd "$(dirname "$0")" && pwd)/run-anim-b3-bluroff"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CFG="$HOME/.config/lumen/config.toml"
mkdir -p "$EV"

bash "$(dirname "$0")/seat-precheck.sh" | tee "$EV/precheck.txt"

cp "$CFG" "$EV/config-BEFORE.toml"
sed -i 's/^enabled = false         # off: windows change at once/enabled = true          # on (the owner'"'"'s combination)/' "$CFG"
sed -i 's/^\[bindings\]/[bindings]\n"Super+F" = "window.fullscreen-toggle"/' "$CFG"
grep -n "^enabled = \|^blur = " "$CFG" | head -3 > "$EV/config-edits.txt"

cd "$ROOT"
LUMEN_BUILD_DIR="$ROOT/build/test" setsid ./scripts/run-desktop.sh --join-seat-session \
  -t 600 --logs "$EV" -- \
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
echo "session B3 up $(date -Is)"
