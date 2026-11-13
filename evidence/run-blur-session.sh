#!/usr/bin/env bash
# panel-blur-fix, seat session A: the owner's combined config at session start
# ([animations] enabled=true + [panel] blur=true), then the live toggle both ways.
#
#   startup probes 1-8 + settled  — acceptance 1 & 3: no crash loop, non-black desktop
#   bright fullscreen window      — the topbar blurs what is behind it (blur on/off/on)
#   sed toggles blur in the live config — acceptance 2: applies without a shell restart
#
# The user's ~/.config/lumen/config.toml is backed up first and restored by the caller
# (restore-config.sh) — byte-identical, sha256-checked. Binaries: this worktree's
# tests-enabled build (LUMEN_BUILD_DIR), the same the ctest suite ran on.
set -u
EV="$(cd "$(dirname "$0")" && pwd)/run-blur-session"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CFG="$HOME/.config/lumen/config.toml"
mkdir -p "$EV"

bash "$(dirname "$0")/seat-precheck.sh" | tee "$EV/precheck.txt"

# The owner's combined config + a fullscreen binding for the bright-window probe.
cp "$CFG" "$EV/config-BEFORE.toml"
sed -i 's/^enabled = false         # off: windows change at once/enabled = true          # on (the owner'"'"'s combination)/' "$CFG"
sed -i 's/^blur = false            # translucent over a blur of what is behind it (where the compositor/blur = true             # translucent over a blur of what is behind it (where the compositor/' "$CFG"
sed -i 's/^\[bindings\]/[bindings]\n"Super+F" = "window.fullscreen-toggle"/' "$CFG"
grep -n "^enabled = \|^\[animations\]" "$CFG" | head -4 > "$EV/config-edits.txt"
grep -n "^blur = \|^\[panel\]" "$CFG" | head -4 >> "$EV/config-edits.txt"
grep -n "Super+F" "$CFG" >> "$EV/config-edits.txt"

cd "$ROOT"
LUMEN_BUILD_DIR="$ROOT/build/test" setsid ./scripts/run-desktop.sh --join-seat-session \
  -t 240 --logs "$EV" -- \
  foot -o colors.background=ffffffff -o colors.foreground=000000ff \
  -e bash -c 'seq 1 400; sleep 9999' \
  > "$EV/driver.log" 2>&1 &
echo "launcher pid $!" > "$EV/launcher.pid"

# Startup probes (like the diagnosis run5 series, whose 8 black frames are the bug).
for _ in $(seq 1 3000); do [ -S /run/user/1000/lumen-0 ] && break; sleep 0.01; done
date -Is > "$EV/probe-times.txt"
i=1
while [ "$i" -le 8 ]; do
  WAYLAND_DISPLAY=lumen-0 timeout 4 grim -t ppm "$EV/startup-$i.ppm" 2>>"$EV/grim-err.log" \
    || echo "shot $i failed" >> "$EV/grim-err.log"
  date -Is >> "$EV/probe-times.txt"
  i=$((i + 1))
done
sleep 3
WAYLAND_DISPLAY=lumen-0 timeout 10 grim -t ppm "$EV/settled.ppm"
echo "settled probe done $(date -Is)"

# Wait for the panel's first configure, then fullscreen the bright window.
for _ in $(seq 1 600); do grep -q "shell.panel: configure" "$EV/shell.log" 2>/dev/null && break; sleep 0.1; done
sleep 1.0
sudo python3 -I "$ROOT/scripts/inject-input.py" --keyboard /dev/input/event3 \
  key KEY_LEFTMETA+KEY_F tap > "$EV/inject-fullscreen.jsonl"
sleep 1.5
WAYLAND_DISPLAY=lumen-0 timeout 10 grim -t ppm "$EV/blur-on-full.ppm"
echo "probe: fullscreen + blur on $(date -Is)"

# Live toggle 1: blur on -> off. The re-created panel logs a new 'panel requested'.
before=$(grep -c "panel requested on output" "$EV/shell.log" 2>/dev/null || echo 0)
sed -i 's/^blur = true             #/blur = false            #/' "$CFG"
for _ in $(seq 1 200); do [ "$(grep -c 'panel requested on output' "$EV/shell.log" 2>/dev/null || echo 0)" -gt "$before" ] && break; sleep 0.1; done
sleep 2.0
WAYLAND_DISPLAY=lumen-0 timeout 10 grim -t ppm "$EV/blur-off-full.ppm"
echo "probe: blur toggled off $(date -Is)"

# Live toggle 2: blur off -> on.
before=$(grep -c "panel requested on output" "$EV/shell.log" 2>/dev/null || echo 0)
sed -i 's/^blur = false            #/blur = true             #/' "$CFG"
for _ in $(seq 1 200); do [ "$(grep -c 'panel requested on output' "$EV/shell.log" 2>/dev/null || echo 0)" -gt "$before" ] && break; sleep 0.1; done
sleep 2.0
WAYLAND_DISPLAY=lumen-0 timeout 10 grim -t ppm "$EV/blur-on-full-2.ppm"
echo "probe: blur toggled on again $(date -Is)"

# Let the session run out its time limit (240 s) — no logout shortcut needed.
wait
echo "session over $(date -Is)"
bash "$(dirname "$0")/seat-precheck.sh" | tee "$EV/postcheck.txt"
