#!/usr/bin/env bash
# Symptom 3b: session start with [panel] blur=true. Startup probes + settled topbar probe.
set -u
EV=/home/dimmus/lumen-wt/raise-the-bar-repro-diagnose/evidence/run5-both-start
mkdir -p "$EV"
cd /home/dimmus/lumen
setsid ./scripts/run-desktop.sh --join-seat-session -t 240 --logs "$EV" -- foot \
  > "$EV/driver.log" 2>&1 &
echo "launcher pid $!" > "$EV/launcher.pid"
for _ in $(seq 1 3000); do [ -S /run/user/1000/lumen-0 ] && break; sleep 0.01; done
date -Is > "$EV/probe-times.txt"
i=1
while [ $i -le 8 ]; do
  WAYLAND_DISPLAY=lumen-0 timeout 4 grim -t ppm "$EV/startup-$i.ppm" 2>>"$EV/grim-err.log" || echo "shot $i failed" >> "$EV/grim-err.log"
  date -Is >> "$EV/probe-times.txt"
  i=$((i + 1))
done
sleep 3
WAYLAND_DISPLAY=lumen-0 timeout 10 grim -t ppm "$EV/settled.ppm"
echo "settled probe done $(date -Is)"
