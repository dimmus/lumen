#!/usr/bin/env bash
# panel-blur-fix, seat session B: the topbar blur's pixel proof.
#
# Session A proved the wire path (blur region set/cleared per toggle, panels re-created,
# zero restarts) but its fullscreen probe was defeated by stacking: a fullscreen window
# covers the panel entirely, and a moved window is constrained to the usable area — no
# window can sit under the topbar. The only content behind the topbar is the background
# layer, so the bright content goes there: a magenta→black vertical gradient, white-hot
# under the panel.
#
#   settled probe          — panel over the bright top, blur on at session start
#   sed toggle off / on    — pixel probes both ways, no shell restart
set -u
EV="$(cd "$(dirname "$0")" && pwd)/run-blur-pixels"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CFG="$HOME/.config/lumen/config.toml"
mkdir -p "$EV"

bash "$(dirname "$0")/seat-precheck.sh" | tee "$EV/precheck.txt"

cp "$CFG" "$EV/config-BEFORE.toml"
sed -i 's|^spec = "lumen"     |spec = "gradient:#ff00ff:#101010:90" |' "$CFG"
sed -i 's/^blur = false            # translucent/blur = true             # translucent/' "$CFG"
grep -n '^spec = \|^blur = ' "$CFG" > "$EV/config-edits.txt"

cd "$ROOT"
LUMEN_BUILD_DIR="$ROOT/build/test" setsid ./scripts/run-desktop.sh --join-seat-session \
  -t 150 --logs "$EV" -- foot > "$EV/driver.log" 2>&1 &
echo "launcher pid $!" > "$EV/launcher.pid"

for _ in $(seq 1 600); do grep -q "shell.panel: configure" "$EV/shell.log" 2>/dev/null && break; sleep 0.1; done
sleep 2.0
WAYLAND_DISPLAY=lumen-0 timeout 10 grim -t ppm "$EV/bright-on.ppm"
echo "probe: blur on (session start) $(date -Is)"

before=$(grep -c "panel requested on output" "$EV/shell.log" 2>/dev/null || echo 0)
sed -i 's/^blur = true             # translucent/blur = false            # translucent/' "$CFG"
for _ in $(seq 1 200); do [ "$(grep -c 'panel requested on output' "$EV/shell.log" 2>/dev/null || echo 0)" -gt "$before" ] && break; sleep 0.1; done
sleep 2.0
WAYLAND_DISPLAY=lumen-0 timeout 10 grim -t ppm "$EV/bright-off.ppm"
echo "probe: blur off $(date -Is)"

before=$(grep -c "panel requested on output" "$EV/shell.log" 2>/dev/null || echo 0)
sed -i 's/^blur = false            # translucent/blur = true             # translucent/' "$CFG"
for _ in $(seq 1 200); do [ "$(grep -c 'panel requested on output' "$EV/shell.log" 2>/dev/null || echo 0)" -gt "$before" ] && break; sleep 0.1; done
sleep 2.0
WAYLAND_DISPLAY=lumen-0 timeout 10 grim -t ppm "$EV/bright-on-2.ppm"
echo "probe: blur on again $(date -Is)"

# End the session cleanly before the limit: Ctrl+Alt+Backspace (logout).
sudo python3 -I "$ROOT/scripts/inject-input.py" --keyboard /dev/input/event3 \
  key KEY_LEFTCTRL+KEY_LEFTALT+KEY_BACKSPACE tap > "$EV/inject-logout.jsonl"
wait
echo "session over $(date -Is)"
bash "$(dirname "$0")/seat-precheck.sh" | tee "$EV/postcheck.txt"
