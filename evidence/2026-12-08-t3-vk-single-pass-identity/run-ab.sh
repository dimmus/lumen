#!/bin/bash
# t3 interleaved A/B: bench_composite --vk --gpu-timing on hasvk, 3x base / 3x task.
# Quiet-CPU hold (/dev/cpu_dma_latency 10 us + governors performance), setarch -R,
# one warm-up round per side before the measured interleaved rounds.
set -u
BASE=/home/dimmus/lumen-wt/t3-base/build/test/bench_composite
TASK=/home/dimmus/lumen-wt/t3-vk-single-pass-identity/build/test/bench_composite
RUN=/tmp/t3-bench
mkdir -p "$RUN"

echo "== quiet CPU hold"
sudo -n sh -c 'exec 9> /dev/cpu_dma_latency && echo 10 >&9 && echo $$ > '"$RUN"'/hold.pid && sleep 3600' &
HOLD=$!
sleep 0.5
sudo -n sh -c "cat /dev/cpu_dma_latency" >/dev/null 2>&1 && echo "hold active" || echo "hold check skipped"
declare -A OLDGOV
for c in /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor; do
  OLDGOV[$c]=$(cat "$c")
  echo performance | sudo -n tee "$c" >/dev/null
done
echo "governors: $(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor) (was ${OLDGOV[/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor]})"

PIN=(taskset -c 2 setarch -R)

bench() { # $1 label, $2 binary
  "${PIN[@]}" "$2" 1920 1080 --vk --gpu-timing > "$RUN/$1.txt" 2>&1
  echo "-- $1 done (exit $?)"
}

hashbench() { # $1 label, $2 binary
  "${PIN[@]}" "$2" 1920 1080 --vk --hash > "$RUN/$1-hash.txt" 2>&1
  echo "-- $1 --hash done (exit $?)"
}

echo "== warm-up (unmeasured)"
bench warmup-base "$BASE"
bench warmup-task "$TASK"

echo "== measured interleaved rounds"
for i in 1 2 3; do
  bench "base-r$i" "$BASE"
  bench "task-r$i" "$TASK"
done

echo "== hash rounds"
for i in 1 2; do
  hashbench "base-h$i" "$BASE"
  hashbench "task-h$i" "$TASK"
done

echo "== governors restored"
for c in "${!OLDGOV[@]}"; do
  echo "${OLDGOV[$c]}" | sudo -n tee "$c" >/dev/null
done
kill "$HOLD" 2>/dev/null
sudo -n pkill -f "sleep 3600" 2>/dev/null
echo "== done"
