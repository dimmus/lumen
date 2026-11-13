#!/usr/bin/env bash
# Symptom 3a: session with the user's config (blur=false), then LIVE-toggle [panel] blur=true.
# Topbar probes before/after; compositor+shell logs redirected by run-desktop.
set -u
EV=/home/dimmus/lumen-wt/raise-the-bar-repro-diagnose/evidence/run3-blur-live
mkdir -p "$EV"
cd /home/dimmus/lumen
setsid ./scripts/run-desktop.sh --join-seat-session -t 300 --logs "$EV" -- foot \
  > "$EV/driver.log" 2>&1 &
echo "launcher pid $!" > "$EV/launcher.pid"
for i in $(seq 1 600); do grep -q "shell.panel: configure" "$EV/shell.log" 2>/dev/null && break; sleep 0.1; done
sleep 1.0
WAYLAND_DISPLAY=lumen-0 timeout 10 grim -t ppm "$EV/blur-off-before.ppm"
echo "probe: before (blur=false) done $(date -Is)"
