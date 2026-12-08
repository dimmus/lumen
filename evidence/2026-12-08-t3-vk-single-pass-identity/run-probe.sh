#!/bin/bash
# Same-binary A/A probe: single-pass vs two-pass on the identical 2-draw opaque
# scene (the 2-pass row appends one invisible premultiplied draw that is culled
# before recording, forcing the intermediate path without changing GPU draws).
set -euo pipefail
BIN=/home/dimmus/lumen-wt/t3-vk-single-pass-identity/build/test/bench_composite
OUT=/home/dimmus/lumen-wt/t3-vk-single-pass-identity/evidence/2026-12-08-t3-vk-single-pass-identity
PIN=(taskset -c 2 setarch -R)

for i in 1 2 3; do
  "${PIN[@]}" "$BIN" 1920 1080 --vk --gpu-timing > "$OUT/probe-r$i.txt" 2>&1
  echo "-- probe-r$i done"
done
