#!/usr/bin/env bash
# panel-blur-fix, seat session C: prove the blur CONVICTS — stripes behind the topbar.
#
# A smooth gradient (session B) cannot tell blur from plain translucency. An 8-px
# black/white striped background can: with blur the stripes smear to grey inside the
# topbar strip while they stay sharp just below it; plain alpha would keep them sharp.
# One toggle off/on, pixel probes at each state.
set -u
EV="$(cd "$(dirname "$0")" && pwd)/run-blur-stripes"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CFG="$HOME/.config/lumen/config.toml"
mkdir -p "$EV"
cp /tmp/lumen-stripes.png "$EV/stripes.png"

bash "$(dirname "$0")/seat-precheck.sh" | tee "$EV/precheck.txt"

cp "$CFG" "$EV/config-BEFORE.toml"
sed -i 's|^spec = "lumen"     |spec = "image:'"$EV"'/stripes.png:fill" |' "$CFG"
sed -i 's/^blur = false            # translucent/blur = true             # translucent/' "$CFG"
grep -n '^spec = \|^blur = ' "$CFG" > "$EV/config-edits.txt"

cd "$ROOT"
LUMEN_BUILD_DIR="$ROOT/build/test" setsid ./scripts/run-desktop.sh --join-seat-session \
  -t 150 --logs "$EV" -- foot > "$EV/driver.log" 2>&1 &
echo "launcher pid $!" > "$EV/launcher.pid"

for _ in $(seq 1 600); do grep -q "shell.panel: configure" "$EV/shell.log" 2>/dev/null && break; sleep 0.1; done
sleep 2.0
WAYLAND_DISPLAY=lumen-0 timeout 10 grim -t ppm "$EV/stripes-on.ppm"
echo "probe: blur on (stripes) $(date -Is)"

before=$(grep -c "panel requested on output" "$EV/shell.log" 2>/dev/null || echo 0)
sed -i 's/^blur = true             # translucent/blur = false            # translucent/' "$CFG"
for _ in $(seq 1 200); do [ "$(grep -c 'panel requested on output' "$EV/shell.log" 2>/dev/null || echo 0)" -gt "$before" ] && break; sleep 0.1; done
sleep 2.0
WAYLAND_DISPLAY=lumen-0 timeout 10 grim -t ppm "$EV/stripes-off.ppm"
echo "probe: blur off (stripes) $(date -Is)"

sudo python3 -I "$ROOT/scripts/inject-input.py" --keyboard /dev/input/event3 \
  key KEY_LEFTCTRL+KEY_LEFTALT+KEY_BACKSPACE tap > "$EV/inject-logout.jsonl"
wait
echo "session over $(date -Is)"
bash "$(dirname "$0")/seat-precheck.sh" | tee "$EV/postcheck.txt"
