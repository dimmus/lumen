#!/usr/bin/env bash
# close-ghost-fix: interactive seat-session driver helpers (adapted from
# animations-post-blur-verify's anim2-ctl.sh).
#
#   EV=<run-dir> evidence/ghost-ctl.sh shot NAME       grim PPM probe + timestamp
#   EV=<run-dir> evidence/ghost-ctl.sh key CHORD       inject-input key tap (event3)
#   EV=<run-dir> evidence/ghost-ctl.sh park            park the pointer at 3100,1700
#
# Nodes (task card / build-run skill, notebook): keyboard /dev/input/event3,
# pointer the held-open uinput ABS mouse (event16), output 3200x1800.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
EV="${EV:?EV=<run-dir>}"
INJ="sudo python3 -I $ROOT/scripts/inject-input.py --keyboard /dev/input/event3 --pointer /dev/input/event18 --output 3200x1800"

case "${1:-}" in
  shot)
    WAYLAND_DISPLAY=lumen-0 timeout 6 grim -t ppm "$EV/$2.ppm" 2>>"$EV/grim-err.log" \
      || echo "shot $2 failed" >>"$EV/grim-err.log"
    echo "$2 $(date -Is)" >>"$EV/probe-times.txt" ;;
  key)
    shift
    $INJ key "$@" tap >"$EV/inject-$RANDOM.jsonl" 2>&1 ;;
  park)
    $INJ move 3100 1700 >"$EV/inject-park-$RANDOM.jsonl" 2>&1 ;;
  *) echo "usage: see header" >&2; exit 2 ;;
esac
