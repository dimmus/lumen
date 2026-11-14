#!/usr/bin/env bash
# close-ghost-fix, session V2 teardown: logout, wait for the driver, postcheck,
# restore the owner's config byte-identical.
set -u
EV="$(cd "$(dirname "$0")" && pwd)/run-ghost-v2"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CFG="$HOME/.config/lumen/config.toml"

sudo python3 -I "$ROOT/scripts/inject-input.py" --keyboard /dev/input/event3 \
  --pointer /dev/input/event18 --output 3200x1800 key KEY_LEFTCTRL+KEY_LEFTALT+KEY_BACKSPACE tap > "$EV/inject-logout.jsonl" 2>&1
for _ in $(seq 1 900); do grep -q "Session ended" "$EV/driver.log" 2>/dev/null && break; sleep 0.5; done
sleep 2

echo "== $(date -Is) ==" > "$EV/postcheck.txt"
if grep -ql lumen-composito /proc/[0-9]*/comm 2>/dev/null; then
  echo "FAIL: lumen-compositor still running" >> "$EV/postcheck.txt"
else echo "ok: no lumen-compositor" >> "$EV/postcheck.txt"; fi
echo "loadavg: $(cat /proc/loadavg)" >> "$EV/postcheck.txt"

sha256sum "$CFG" | tee "$EV/config-sha256-AFTER-TEST.txt"
cp "$EV/config-BEFORE.toml" "$CFG"
cmp "$EV/config-BEFORE.toml" "$CFG" && echo "cmp: config restored byte-identical"
sha256sum "$CFG" | tee "$EV/config-sha256-RESTORED.txt"
echo "session V2 down $(date -Is)"
