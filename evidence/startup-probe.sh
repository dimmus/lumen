#!/usr/bin/env bash
# startup-probe.sh DIR N — wait for the lumen-0 socket, then N grim PPM probes back to back.
set -u
D=$1; N=$2
T0=$(date +%s%N)
for _ in $(seq 1 400); do [ -S /run/user/1000/lumen-0 ] && break; sleep 0.05; done
T1=$(date +%s%N)
echo "socket up after $(( (T1 - T0) / 1000000 )) ms"
i=1
while [ "$i" -le "$N" ]; do
  WAYLAND_DISPLAY=lumen-0 timeout 4 grim -t ppm "$D/startup-$i.ppm" 2>>"$D/grim-err.log" \
    || echo "shot $i failed"
  i=$((i + 1))
done
date -Is
