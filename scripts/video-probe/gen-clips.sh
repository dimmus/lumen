#!/usr/bin/env bash
# Phase-0 video probe: generate the two test clips into a NON-REPO temp dir.
# They are deliberately never committed (each is tens of MB of ffmpeg testsrc2),
# and the same files are reused as the baseline clips of the later
# video-bench-compare phase, so they live in /var/tmp (survives a reboot-less
# run sequence) rather than in XDG_RUNTIME_DIR.
#
#   scripts/video-probe/gen-clips.sh [--force] [DIR]
#
# Clips (per the phase-0 task card):
#   probe-h264-1080p60.mp4   1920x1080 @60 fps, 2 min, H.264 — the hardware
#                            decode case (Broadwell i965 does H.264 VLD)
#   probe-hevc-1080p.mp4     1920x1080 @30 fps, 2 min, HEVC — the software
#                            decode case (i965 2.4.5 has no HEVC profile)
# Both are video-only: no audio dependency in the client under test.
set -euo pipefail

# Flags come before the positional DIR: --force shifts away first, so a bare
# `--force` keeps the default dir and `--force DIR` keeps DIR.
FORCE=0
if [[ "${1:-}" == "--force" ]]; then FORCE=1; shift; fi
PROBE_HOME="${1:-${TMPDIR:-/var/tmp}/lumen-video-probe}"
DUR=120

mkdir -p "$PROBE_HOME"

gen_h264() {
  local out="$PROBE_HOME/probe-h264-1080p60.mp4"
  ffmpeg -y -hide_banner -loglevel error \
    -f lavfi -i "testsrc2=size=1920x1080:rate=60:duration=$DUR" \
    -c:v libx264 -preset veryfast -crf 23 -pix_fmt yuv420p "$out"
  echo "$out"
}

gen_hevc() {
  local out="$PROBE_HOME/probe-hevc-1080p.mp4"
  ffmpeg -y -hide_banner -loglevel error \
    -f lavfi -i "testsrc2=size=1920x1080:rate=30:duration=$DUR" \
    -c:v libx265 -preset veryfast -crf 28 -pix_fmt yuv420p "$out"
  echo "$out"
}

# Generate only what is missing; --force regenerates both. Reuse keeps the
# compare-phase clips bit-identical to this phase's.
if (( FORCE )) || [[ ! -s "$PROBE_HOME/probe-h264-1080p60.mp4" || ! -s "$PROBE_HOME/probe-hevc-1080p.mp4" ]]; then
  echo "generating clips into $PROBE_HOME" >&2
  gen_h264
  gen_hevc
fi

for f in "$PROBE_HOME"/probe-*.mp4; do
  ffprobe -v error -select_streams v:0 \
    -show_entries stream=codec_name,width,height,avg_frame_rate,duration -of csv=p=0 "$f" \
    | sed "s|^|$(basename "$f"): |"
done
echo "$PROBE_HOME"
