#!/usr/bin/env bash
# DIAGNOSTIC (not part of the bench matrix): when does a player's surface go
# black on the live compositor, and what brings it back? One ticket, ~3 min.
#   scripts/seat-lock.sh with bench video-compare --no-preflight -- \
#       scripts/video-compare/diag-grab.sh OUTDIR
set -u
source "$(cd "$(dirname "$0")" && pwd)/common.sh"
OUT=$1
CELL_DIR=$OUT
mkdir -p "$OUT"
say() { printf '%s\n' "diag: $*" | tee -a "$OUT/diag.log" >&2; }
start_wiggle() { ( while [[ ! -f "$OUT/.stopw" ]]; do
    sudo -n python3 -I "$BENCH_ROOT/scripts/inject-input.py" --pointer "$POINTER_DEV" \
        --keyboard "${KEYBOARD_DEV:-}" --output 3200x1800 --tag video-bench \
        move 1 0 >> "$OUT/inject.log" 2>&1 || true; sleep 0.4; done ) & WIG=$!; }
stop_wiggle() { : > "$OUT/.stopw"; wait "${WIG:-}" 2>/dev/null; rm -f "$OUT/.stopw"; }
grab() { start_wiggle; timeout 10 grim -o eDP-1 "$OUT/$1.png" 2>>"$OUT/grim.log"; stop_wiggle; }
luma() { # mean pixel level of a grab (0=black)
    ffmpeg -hide_banner -loglevel error -i "$1" -vf "scale=160:90,format=gray" \
        -f rawvideo -pix_fmt gray - 2>/dev/null |
        python3 -I -c "import sys,statistics as st; b=sys.stdin.buffer.read(); print(round(st.mean(b),1) if b else 'none')"
}
CLIP=/var/tmp/lumen-video-probe/probe-h264-1080p60.mp4
COMP_PID=$(find_compositor_pid || true)
say "compositor=$COMP_PID scale=$(output_scale)"

ensure_inject_pointer && pointer_is_inject && say "pointer=$POINTER_DEV" || say "no pointer"
wiggle_onto() { # move the cursor onto X Y (logical)
    sudo -n python3 -I "$BENCH_ROOT/scripts/inject-input.py" \
        --pointer "$POINTER_DEV" --keyboard "${KEYBOARD_DEV:-}" \
        --output 3200x1800 --tag video-bench move "$(( $1 * SCALE ))" "$(( $2 * SCALE ))" \
        >> "$OUT/inject.log" 2>&1
}

# ── mpv ──
SOCK="$XDG_RUNTIME_DIR/diag-mpv.sock"; rm -f "$SOCK"
mpv --no-config --vo=gpu-next --gpu-context=wayland --hwdec=auto --osc=no \
    --autofit=1600x900 --input-ipc-server="$SOCK" \
    --log-file="$OUT/mpv.log" "$CLIP" > "$OUT/mpv-stdout.log" 2>&1 &
MPID=$!
mpv_get() { python3 -I - "$SOCK" "$1" <<'PYEOF'
import json, socket, sys
try:
    s = socket.socket(socket.AF_UNIX); s.settimeout(2.0); s.connect(sys.argv[1])
    s.send((json.dumps({"command": ["get_property", sys.argv[2]]}) + "\n").encode())
    buf = b""
    while b"\n" not in buf:
        d = s.recv(4096)
        if not d: break
        buf += d
    r = json.loads(buf.decode())
    print(r.get("data") if r.get("error") == "success" else "")
except Exception:
    print("")
PYEOF
}
mpv_cmd() { python3 -I - "$SOCK" "$1" <<'PYEOF'
import json, socket, sys
try:
    s = socket.socket(socket.AF_UNIX); s.settimeout(2.0); s.connect(sys.argv[1])
    s.send((json.dumps({"command": json.loads(sys.argv[2])}) + "\n").encode())
    s.recv(4096)
except Exception:
    pass
PYEOF
}
for _ in $(seq 1 30); do sleep 0.5; W=$(window_by_pid "$MPID"); [[ -n "$W" ]] && break; done
read -r WX WY WW WH _ _ <<< "$W"
say "mpv window at $WX,$WY ${WW}x$WH"
sleep 12   # playing
grab a-mpv-playing; say "A playing: luma=$(luma "$OUT/a-mpv-playing.png")"
mpv_cmd '["set_property", "pause", true]'
sleep 2
grab b-mpv-paused; say "B paused+2s: luma=$(luma "$OUT/b-mpv-paused.png")"
wiggle_onto $(( WX + WW / 2 )) $(( WY + WH / 2 ))
sleep 1.5
grab c-mpv-hover; say "C paused+hover: luma=$(luma "$OUT/c-mpv-hover.png")"
mpv_cmd '["frame-step"]'; sleep 1.5
grab d-mpv-framestep; say "D paused+frame-step: luma=$(luma "$OUT/d-mpv-framestep.png") pos=$(mpv_get time-pos)"
mpv_cmd '["quit"]'; wait "$MPID" 2>/dev/null

# ── lumen-video ──
env LUMEN_LOG=info "$BENCH_ROOT/build/test/lumen-video" "$CLIP" > "$OUT/lv.log" 2>&1 &
LPID=$!
for _ in $(seq 1 30); do sleep 0.5; W=$(window_by_pid "$LPID"); [[ -n "$W" ]] && break; done
sleep 10   # playing
assert_our_window_focused "$LPID" && "$CTL" action window.fullscreen-toggle >/dev/null 2>&1
sleep 2.5
grab e-lv-playing-fullscreen; say "E lv fullscreen PLAYING: luma=$(luma "$OUT/e-lv-playing-fullscreen.png")"
# pause while fullscreen (the smoke's fullscreen bar coords)
if pointer_is_inject; then
    OUT_H=$(output_px | awk '{print $2}')
    LOGICAL_H=$(( OUT_H / SCALE ))
    inject_click 51 $(( LOGICAL_H - 28 ))
    sleep 1.5
    say "lv paused in fullscreen: $(grep -cF 'paused (mpv)' "$OUT/lv.log") confirmations"
fi
grab f-lv-paused-fullscreen; say "F lv fullscreen PAUSED: luma=$(luma "$OUT/f-lv-paused-fullscreen.png")"
# frame-advance equivalent for lumen: seek via the seek bar is not exact —
# instead toggle back to windowed while paused and see if the frame returns
assert_our_window_focused "$LPID" && "$CTL" action window.fullscreen-toggle >/dev/null 2>&1
sleep 2.5
grab g-lv-paused-windowed-restore; say "G lv windowed restore PAUSED: luma=$(luma "$OUT/g-lv-paused-windowed-restore.png")"
kill "$LPID" 2>/dev/null
wait "$LPID" 2>/dev/null
say "done"
