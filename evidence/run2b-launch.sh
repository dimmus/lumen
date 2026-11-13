#!/usr/bin/env bash
# A/B for symptom 2: same startup probe burst with animations DISABLED.
set -u
EV=/home/dimmus/lumen-wt/raise-the-bar-repro-diagnose/evidence/run2b-anim-off-start
mkdir -p "$EV"
cd /home/dimmus/lumen
setsid ./scripts/run-desktop.sh --join-seat-session -t 120 --logs "$EV" -- foot \
  > "$EV/driver.log" 2>&1 &
echo "launcher pid $!" > "$EV/launcher.pid"
for _ in $(seq 1 3000); do [ -S /run/user/1000/lumen-0 ] && break; sleep 0.01; done
date -Is > "$EV/probe-times.txt"
i=1
while [ $i -le 14 ]; do
  WAYLAND_DISPLAY=lumen-0 timeout 4 grim -t ppm "$EV/startup-$i.ppm" 2>>"$EV/grim-err.log" || echo "shot $i failed" >> "$EV/grim-err.log"
  date -Is >> "$EV/probe-times.txt"
  i=$((i + 1))
done
