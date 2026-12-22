#!/usr/bin/env bash
# Phase-0 video probe: the evidence run. Plays both clips in standalone mpv
# (--gpu-context=wayland and --vo=dmabuf-wayland, with the hardware-decode
# flag), queries hwdec-current over mpv's IPC while playing, then runs the
# libmpv/EGL probe client (probe.c) — all against the Wayland compositor of
# the session this run JOINS. No compositor is started here.
#
# MUST run under the seat broker (unbrokered seat evidence is INVALID):
#
#   scripts/seat-lock.sh with bench video-probe -- \
#       scripts/video-probe/run-probe.sh [EVIDENCE_DIR]
#
# Generate the clips and build the probe client BEFORE taking the ticket
# (both are pure CPU work; the ticket holds the display runs only):
#
#   scripts/video-probe/gen-clips.sh && scripts/video-probe/build.sh
#
# Evidence: everything the gate needs lands in EVIDENCE_DIR — the seat-lock
# acquired line is in run.log (captured by the wrapping invocation), the
# ticket is restated in summary.txt, each playback leaves a log + IPC samples,
# the probe leaves its PROBE: lines, and summary.txt ends with the
# GO / NO-GO decision.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
PROBE_HOME="${TMPDIR:-/var/tmp}/lumen-video-probe"
EVID="${1:-$ROOT/scripts/video-probe/evidence/$(date +%Y-%m-%d)-video-egl-probe}"

[[ -n "${LUMEN_SEAT_TICKET:-}" ]] || {
  echo "run-probe: must run under the seat broker:" >&2
  echo "  scripts/seat-lock.sh with bench video-probe -- $0" >&2
  exit 2
}
mkdir -p "$EVID"
: >"$EVID/summary.txt"

say() { printf '%s\n' "$*" | tee -a "$EVID/summary.txt"; }

# --- environment ---------------------------------------------------------------
command -v mpv >/dev/null || { say "FAIL: mpv not found"; exit 2; }
bash "$ROOT/scripts/video-probe/gen-clips.sh" "$PROBE_HOME" >"$EVID/clips.txt" 2>&1
CLIP_H264="$PROBE_HOME/probe-h264-1080p60.mp4"
CLIP_HEVC="$PROBE_HOME/probe-hevc-1080p.mp4"
[[ -s "$CLIP_H264" && -s "$CLIP_HEVC" ]] || { say "FAIL: clips missing"; exit 2; }

# The probe client binary is built off-seat; build it if missing.
PROBE_BIN="$PROBE_HOME/build/probe"
if [[ ! -x "$PROBE_BIN" ]]; then
  PROBE_BIN="$(bash "$ROOT/scripts/video-probe/build.sh")"
fi

if [[ -z "${WAYLAND_DISPLAY:-}" ]]; then
  if [[ -S "$XDG_RUNTIME_DIR/lumen-0" ]]; then
    export WAYLAND_DISPLAY=lumen-0
  elif [[ -S "$XDG_RUNTIME_DIR/wayland-0" ]]; then
    export WAYLAND_DISPLAY=wayland-0
  else
    say "FAIL: no Wayland socket in $XDG_RUNTIME_DIR (lumen-0 / wayland-0) — join a live session first"
    exit 2
  fi
fi
[[ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ]] || {
  say "FAIL: WAYLAND_DISPLAY=$WAYLAND_DISPLAY but $XDG_RUNTIME_DIR/$WAYLAND_DISPLAY is not a socket"
  exit 2
}

say "host drivers: $(for d in /sys/class/drm/card*/device/driver; do basename "$(readlink -f "$d")"; done | sort -u | tr '\n' ' ')"
say "seat ticket:  ${LUMEN_SEAT_TICKET} (class ${LUMEN_SEAT_CLASS:-?})"
say "wayland:      XDG_RUNTIME_DIR=$XDG_RUNTIME_DIR WAYLAND_DISPLAY=$WAYLAND_DISPLAY"
say "mpv:          $(mpv --version | head -1)"
say "libmpv API:   $(pkg-config --modversion mpv)"
say "vaapi:        $(vainfo 2>&1 | grep -m1 'Driver version' || echo 'n/a')"
# The card says --hwdec=vaauto; mpv 0.42 dropped that alias ("Unsupported
# hwdec: vaauto", probed in the aborted first attempt). Probe it at runtime
# and fall back to the equivalent modern spelling, recording the choice.
# Capture-then-grep: grep -q + pipefail would turn a matched pipeline into
# a failure (mpv's SIGPIPE on the early-exiting grep) and misdetect — that
# exact bug chose vaauto in the aborted second attempt.
HWDEC=auto
probe_out=$(mpv --no-config --hwdec=vaauto --vo=null --frames=1 "$CLIP_H264" 2>&1 || true)
if grep -q 'Unsupported hwdec' <<<"$probe_out"; then
  say "hwdec flag:   vaauto unsupported by this mpv — using --hwdec=auto (auto == vaapi here; ipc hwdec-current is the recorded evidence)"
else
  HWDEC=vaauto
  say "hwdec flag:   vaauto accepted — using --hwdec=vaauto"
fi
say ""

# --- mpv IPC sampling ----------------------------------------------------------
mpv_get() { # SOCKET PROPERTY -> one JSON reply line (or "")
  python3 - "$1" "$2" <<'PYEOF'
import json, socket, sys
try:
    s = socket.socket(socket.AF_UNIX)
    s.settimeout(2.0)
    s.connect(sys.argv[1])
    s.send((json.dumps({"command": ["get_property", sys.argv[2]]}) + "\n").encode())
    buf = b""
    while b"\n" not in buf:
        d = s.recv(4096)
        if not d:
            break
        buf += d
    print(buf.decode().strip())
except Exception:
    print("")
PYEOF
}

# Full-length playback (the clips are 2 min); exit code 0 == played to EOF.
# The IPC socket lives in XDG_RUNTIME_DIR: unix socket paths cap at 107
# bytes, and the evidence dir's path alone already reaches that.
run_mpv() { # NAME CLIP [extra mpv args...]
  local name=$1 clip=$2
  shift 2
  local sock="${XDG_RUNTIME_DIR}/video-probe-ipc-$name.sock"
  local ipc="$EVID/mpv-$name-ipc.txt"
  local log="$EVID/mpv-$name.log" rc
  rm -f "$sock"
  : >"$ipc"
  say "== mpv $name: $(basename "$clip") $* =="
  mpv --no-config --input-ipc-server="$sock" --log-file="$log" \
    "$@" "$clip" &
  local pid=$!
  while kill -0 "$pid" 2>/dev/null; do
    printf 't=%s hwdec-current=%s time-pos=%s\n' "$(date +%H:%M:%S)" \
      "$(mpv_get "$sock" hwdec-current)" "$(mpv_get "$sock" time-pos)" >>"$ipc"
    sleep 2
  done
  wait "$pid" && rc=0 || rc=$?
  say "   exit=$rc  ipc_samples=$(grep -c . "$ipc")  hwdec_seen: $(grep -o 'hwdec-current=[^ ]*' "$ipc" | sort -u | tr '\n' ' ')"
  say "   verdict=$([[ $rc -eq 0 ]] && echo PLAYED || echo FAILED)"
  rm -f "$sock"
}

run_mpv h264-gpu "$CLIP_H264" --gpu-context=wayland "--hwdec=$HWDEC"
run_mpv h264-dmabuf "$CLIP_H264" --vo=dmabuf-wayland "--hwdec=$HWDEC"
run_mpv hevc-gpu "$CLIP_HEVC" --gpu-context=wayland "--hwdec=$HWDEC"
run_mpv hevc-dmabuf "$CLIP_HEVC" --vo=dmabuf-wayland "--hwdec=$HWDEC"

# --- the probe client ----------------------------------------------------------
say "== probe.c: libmpv render API on Lumen-provided EGL surface =="
timeout 180 "$PROBE_BIN" "$CLIP_H264" >"$EVID/probe.log" 2>&1 && probe_rc=0 || probe_rc=$?
say "   exit=$probe_rc"
grep -E 'MPV_RENDER_API_OPENGL|frames=' "$EVID/probe.log" | tail -4 | sed 's/^/   | /' |
  while IFS= read -r l; do say "$l"; done
if [[ $probe_rc -eq 0 ]] &&
  grep -q 'MPV_RENDER_API_OPENGL initialized on Lumen-provided EGL surface' "$EVID/probe.log"; then
  say "   verdict=RENDERED"
else
  say "   verdict=FAILED"
fi

# --- GO / NO-GO ----------------------------------------------------------------
# The phase-0 gate question: do libmpv/EGL/Wayland clients render on
# lumen-compositor — the player architecture is the embedded libmpv render
# API on an EGL surface (probe.c). The --vo=dmabuf-wayland runs are the
# compare-phase baseline and are recorded SEPARATELY, not folded into the
# gate: they fail inside mpv before any frame reaches the compositor unless
# the compositor's dmabuf feedback advertises NV12 (wire_dmabuf.cpp
# advertises AR24/XR24 linear only; lx.gfx imports RGB32 fourccs only —
# see the evidence NOTE and .zcode/TODO.md for the render-path fix).
gpu_played=$(awk '/== mpv (h264|hevc)-gpu/ {s=1; next} s && /verdict=/ {
  if ($0 ~ /PLAYED/) c++; s=0 } END { print c + 0 }' "$EVID/summary.txt")
dmabuf_played=$(awk '/== mpv .*-dmabuf/ {s=1; next} s && /verdict=/ {
  if ($0 ~ /PLAYED/) c++; s=0 } END { print c + 0 }' "$EVID/summary.txt")
# IPC is evidence only when a sample actually carried mpv's success reply with
# a non-empty data. mpv_get prints the raw JSON reply or "" on any failure, so
# a dead socket yields empty `hwdec-current=` lines — there is no sentinel to
# grep for (the old literal matched nothing, so ipc_hwdec could never miss and
# the GO text claimed IPC evidence the check did not enforce).
ipc_hwdec=OK
grep -Eq 'hwdec-current=\{"data":"[^"]+".*"error":"success"\}' \
  "$EVID/mpv-h264-gpu-ipc.txt" || ipc_hwdec=MISS
probe_ok=OK
grep -q 'verdict=RENDERED' "$EVID/summary.txt" || probe_ok=MISS

say ""
if [[ "$gpu_played" -eq 2 && "$ipc_hwdec" == OK && "$probe_ok" == OK ]]; then
  say "DECISION (phase-0 gate): GO — libmpv/EGL/Wayland client path proven on lumen-compositor (gpu-context playbacks 2/2 with IPC hwdec-current, probe rendered via MPV_RENDER_API_OPENGL)."
else
  say "DECISION (phase-0 gate): NO-GO — gpu_played=$gpu_played/2 ipc_hwdec=$ipc_hwdec probe=$probe_ok; inspect the per-run verdicts above."
fi
say "dmabuf-wayland baseline: $dmabuf_played/2 played — failures exit inside mpv (vo init), see the mpv-*-dmabuf.log and the evidence NOTE for the NV12 feedback/import gap."

