#!/usr/bin/env bash
# The bench driver: runs the full comparison matrix, one brokered bench ticket
# per cell (a long run-wide ticket would sit on the seat between cells — the
# broker contract is one ticket per job, and each cell IS one job; the
# per-cell run.log then carries the acquired line, which the report quotes).
#
#   scripts/video-compare/measure.sh [EVID_DIR]            # the full matrix
#   scripts/video-compare/measure.sh EVID_DIR P CLIP REP   # one cell (rerun)
#
# Full matrix: 4 players × 2 clips × 3 repeats, interleaved rep-major so slow
# host drift cannot bias one player's repeats. Cells with an existing
# cell.json are skipped, so any subset can be rerun after a fix.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
EVID="${1:-$HERE/evidence/$(date +%Y-%m-%d)-video-bench-compare}"
mkdir -p "$EVID"
echo "measure: evidence dir $EVID" >&2

PLAYERS=(lumen-video mpv-gpunext vlc mpv-dmabuf)
CLIPS=(h264 hevc)
REPS=3

CELLS=()
if (( $# >= 4 )); then
    CELLS+=("$2" "$3" "$4")
else
    for rep in $(seq 1 "$REPS"); do
        for player in "${PLAYERS[@]}"; do
            for clip in "${CLIPS[@]}"; do
                CELLS+=("$player" "$clip" "$rep")
            done
        done
    done
fi

n_run=0 n_skip=0 n_fail=0
i=0
while (( i < ${#CELLS[@]} )); do
    player=${CELLS[i]:-} clip=${CELLS[i+1]:-} rep=${CELLS[i+2]:-1}
    i=$((i+3))
    [[ -n "$player" && -n "$clip" ]] || continue
    out="$EVID/cell-$player-$clip-$rep"
    if [[ -s "$out/cell.json" ]]; then
        echo "measure: skip $player:$clip:$rep (cell.json exists)" >&2
        n_skip=$((n_skip+1))
        continue
    fi
    mkdir -p "$out"
    echo "measure: cell $player:$clip:$rep → $out" >&2
    if "$HERE/../../scripts/seat-lock.sh" with bench video-compare --no-preflight -- \
        "$HERE/run-cell.sh" "$player" "$clip" "$rep" "$out" \
        > "$out/run.log" 2>&1; then
        n_run=$((n_run+1))
        grep -q 'seat-lock: acquired' "$out/run.log" \
            || echo "measure: WARN $out/run.log carries no acquired line" >&2
    else
        rc=$?
        n_fail=$((n_fail+1))
        echo "measure: cell $player:$clip:$rep driver rc=$rc (see run.log)" >&2
    fi
done

echo "measure: done run=$n_run skip=$n_skip fail=$n_fail evidence=$EVID" >&2
