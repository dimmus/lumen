#!/usr/bin/env bash
# animations-post-blur-verify: interactive seat-session driver helpers.
#
# The two sessions (run-anim-live2, run-anim-start2) are launched by their
# *-launch.sh scripts; between launch and finish the operator drives the desktop
# and takes probes through THIS script, so every probe/toggle/injection of the
# record is a committed, reproducible command:
#
#   EV=<run-dir> evidence/anim2-ctl.sh shot NAME       grim PPM probe + timestamp
#   EV=<run-dir> evidence/anim2-ctl.sh shotpng NAME    shot + lossless PNG copy
#   EV=<run-dir> evidence/anim2-ctl.sh gen             count of 'config: generation' lines
#   EV=<run-dir> evidence/anim2-ctl.sh flip anim-on|anim-off|blur-on|blur-off
#                     sed the live config, then wait for the next generation line
#                     and record the [t_flip, t_seen] bracket in toggles.txt
#   EV=<run-dir> evidence/anim2-ctl.sh key CHORD       inject-input key tap (event3)
#   EV=<run-dir> evidence/anim2-ctl.sh park            park the pointer at 3100,1700
#   EV=<run-dir> evidence/anim2-ctl.sh panel-count     count of 'panel requested' lines
#
# Nodes (task card / build-run skill, notebook): keyboard /dev/input/event3,
# pointer /dev/input/event16 (uinput ABS mouse, held open by uinput-mouse.py),
# output 3200x1800.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
EV="${EV:?EV=<run-dir>}"
CFG="$HOME/.config/lumen/config.toml"
INJ="sudo python3 -I $ROOT/scripts/inject-input.py --keyboard /dev/input/event3 --pointer /dev/input/event16 --output 3200x1800"

gen() { grep -c "config: generation" "$EV/compositor.log" 2>/dev/null || echo 0; }

case "${1:-}" in
  shot)
    WAYLAND_DISPLAY=lumen-0 timeout 6 grim -t ppm "$EV/$2.ppm" 2>>"$EV/grim-err.log" \
      || echo "shot $2 failed" >>"$EV/grim-err.log"
    echo "$2 $(date -Is)" >>"$EV/probe-times.txt" ;;
  shotpng)
    WAYLAND_DISPLAY=lumen-0 timeout 6 grim -t ppm "$EV/$2.ppm" 2>>"$EV/grim-err.log" \
      || echo "shot $2 failed" >>"$EV/grim-err.log"
    echo "$2 $(date -Is)" >>"$EV/probe-times.txt"
    python3 -I "$ROOT/evidence/ppm2png.py" "$EV/$2.ppm" "$EV/$2.png" >>"$EV/png-convert.log" 2>&1 ;;
  gen) gen ;;
  panel-count) grep -c "panel requested on output" "$EV/shell.log" 2>/dev/null || echo 0 ;;
  flip)
    before=$(gen)
    t_flip=$(date -Is)
    case "$2" in
      anim-on)  sed -i 's/^enabled = false         # off: windows change at once/enabled = true          # on/' "$CFG" ;;
      anim-off) sed -i 's/^enabled = true          # on/enabled = false         # off: windows change at once/' "$CFG" ;;
      blur-on)  sed -i 's/^blur = false            # translucent over a blur of what is behind it (where the compositor/blur = true             # translucent over a blur of what is behind it (where the compositor/' "$CFG" ;;
      blur-off) sed -i 's/^blur = true             # translucent/blur = false            # translucent/' "$CFG" ;;
      *) echo "unknown flip $2" >&2; exit 2 ;;
    esac
    # The compositor watches + debounces (~100 ms): wait for the new generation line.
    for _ in $(seq 1 200); do [ "$(gen)" -gt "$before" ] && break; sleep 0.05; done
    t_seen=$(date -Is)
    newgen=$(gen)
    echo "$2 gen=$newgen flip=$t_flip seen=$t_seen" | tee -a "$EV/toggles.txt"
    [ "$newgen" -gt "$before" ] || { echo "WARN: no new generation line" >&2; exit 1; } ;;
  key)
    shift
    $INJ key "$@" tap >"$EV/inject-$RANDOM.jsonl" 2>&1 ;;
  park)
    $INJ move 3100 1700 >"$EV/inject-park-$RANDOM.jsonl" 2>&1 ;;
  *) echo "usage: see header" >&2; exit 2 ;;
esac
