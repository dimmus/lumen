#!/usr/bin/env bash
# animations-post-blur-verify, session A teardown: log out (Ctrl+Alt+Backspace),
# wait for the driver, postcheck, restore the owner's config byte-identical.
set -u
EV="$(cd "$(dirname "$0")" && pwd)/run-anim-live2"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CFG="$HOME/.config/lumen/config.toml"

sudo python3 -I "$ROOT/scripts/inject-input.py" --keyboard /dev/input/event3 \
  key KEY_LEFTCTRL+KEY_LEFTALT+KEY_BACKSPACE tap > "$EV/inject-logout.jsonl" 2>&1
for _ in $(seq 1 900); do grep -q "Session ended" "$EV/driver.log" 2>/dev/null && break; sleep 0.5; done
sleep 2
bash "$(dirname "$0")/seat-precheck.sh" | tee "$EV/postcheck.txt"

sha256sum "$CFG" | tee "$EV/config-sha256-AFTER-TEST.txt"
cp "$EV/config-BEFORE.toml" "$CFG"
cmp "$EV/config-BEFORE.toml" "$CFG" && echo "cmp: config restored byte-identical"
sha256sum "$CFG" | tee "$EV/config-sha256-RESTORED.txt"
echo "session A down $(date -Is)"
