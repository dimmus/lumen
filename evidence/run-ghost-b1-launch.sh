#!/usr/bin/env bash
# close-ghost-fix, session B1 (run-ghost-b1): instrumented reproduction of the B3
# protocol on this tree — [animations] enabled=true from the start (blur left as
# the owner has it), open foot, close it with Alt+F4, probe. The build carries
# temporary GHOSTDBG debug logging in window_animation.cpp (to be reverted after
# diagnosis; the log lines are what this session exists to collect).
set -u
EV="$(cd "$(dirname "$0")" && pwd)/run-ghost-b1"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CFG="$HOME/.config/lumen/config.toml"
mkdir -p "$EV"

echo "== $(date -Is) ==" > "$EV/precheck.txt"
echo "loadavg: $(cat /proc/loadavg)" >> "$EV/precheck.txt"
if grep -ql lumen-composito /proc/[0-9]*/comm 2>/dev/null; then
  echo "FAIL: lumen-compositor running" >> "$EV/precheck.txt"
else echo "ok: no lumen-compositor" >> "$EV/precheck.txt"; fi
if pgrep -f "^bash .*-smoke\.sh" >/dev/null; then
  echo "FAIL: a smoke is running" >> "$EV/precheck.txt"
else echo "ok: no smoke running" >> "$EV/precheck.txt"; fi
for c in /sys/class/drm/card*/device/driver; do readlink -f "$c" >> "$EV/precheck.txt"; done
loginctl list-sessions --no-pager 2>/dev/null | head -6 >> "$EV/precheck.txt"

cp "$CFG" "$EV/config-BEFORE.toml"
sed -i 's/^enabled = false         # off: windows change at once/enabled = true          # on (the owner'"'"'s combination)/' "$CFG"
grep -n "^enabled = " "$CFG" | head -2 > "$EV/config-edits.txt"
sha256sum "$CFG" | tee "$EV/config-sha256-BEFORE-EDIT.txt"

cd "$ROOT"
LUMEN_BUILD_DIR="$ROOT/build/test" setsid ./scripts/run-desktop.sh --join-seat-session \
  -t 300 --logs "$EV" -- \
  foot -o colors.background=ffffffff -o colors.foreground=000000ff \
    -e bash -c 'seq 1 400; sleep 9999' \
  > "$EV/driver.log" 2>&1 &
echo "launcher pid $!" > "$EV/launcher.pid"

for _ in $(seq 1 3000); do [ -S /run/user/1000/lumen-0 ] && break; sleep 0.01; done
for _ in $(seq 1 600); do grep -q "shell.panel: configure" "$EV/shell.log" 2>/dev/null && break; sleep 0.1; done
sleep 3
date -Is > "$EV/probe-times.txt"
sudo python3 -I "$ROOT/scripts/inject-input.py" --keyboard /dev/input/event3 \
  --pointer /dev/input/event18 --output 3200x1800 move 3100 1700 >/dev/null 2>&1
echo "session B1 up $(date -Is)"
