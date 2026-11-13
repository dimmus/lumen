#!/usr/bin/env bash
# animations-post-blur-verify, session B5 (run-anim-b5-prefix): the pre-fix
# tree A/B for the floating close-fade stale-window reproduction — the SAME
# protocol as B3/B4 (animations=true, blur=false, open+close a floating
# terminal) against MAIN's diagnosis-era release build (0394e7c + memory-only
# commits; binaries built 2026-11-13 18:58, verified no rebuild needed).
# Teardown: manual, artifacts into this dir (see the report).
set -u
EV="$(cd "$(dirname "$0")" && pwd)/run-anim-b5-prefix"
ROOT=/home/dimmus/lumen          # the MAIN checkout — pre-fix source + build
CFG="$HOME/.config/lumen/config.toml"
mkdir -p "$EV"

bash "$(cd "$(dirname "$0")" && pwd)/seat-precheck.sh" | tee "$EV/precheck.txt"

cp "$CFG" "$EV/config-BEFORE.toml"
sed -i 's/^enabled = false         # off: windows change at once/enabled = true          # on (the owner'"'"'s combination)/' "$CFG"
grep -n "^enabled = \|^blur = " "$CFG" | head -3 > "$EV/config-edits.txt"

cd "$ROOT"
LUMEN_BUILD_DIR="$ROOT/build/release" setsid ./scripts/run-desktop.sh --join-seat-session \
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
echo "session B5 up $(date -Is)"
