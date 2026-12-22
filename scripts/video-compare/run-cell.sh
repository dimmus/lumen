#!/usr/bin/env bash
# One bench cell: PLAYER × CLIP × REP on the LIVE seat session, under the
# caller's bench ticket.
#
#   scripts/video-compare/run-cell.sh <player> <clip> <rep> <outdir>
#
# player: lumen-video | mpv-gpunext | mpv-dmabuf | vlc
# clip:   h264 | hevc      (the probe clips, reused unchanged)
#
# The cell: launch the player as an ordinary client of the running compositor →
# settle 6 s → sample 60 s (CPU%, RssAnon, Pss, drops, position, fps at 1 Hz) →
# pause the player → full-output grab (the scaled-window quality grab) →
# fullscreen via the compositor action → second grab (the 1:1 cross-check) →
# quit cleanly. Evidence lands in outdir: run.log (the broker's acquired line
# is written by the CALLER's redirect), cpu.csv, player/mpv/vlc logs, window
# JSONs, the grabs, cell.json.
#
# MUST run under the seat broker:
#   scripts/seat-lock.sh with bench video-compare --no-preflight -- \
#       scripts/video-compare/run-cell.sh "$PLAYER" "$CLIP" "$REP" "$OUT"
set -u

PLAYER=$1 CLIP=$2 REP=$3 OUT=$4

# shellcheck source=common.sh
source "$(cd "$(dirname "$0")" && pwd)/common.sh"

[[ -n "${LUMEN_SEAT_TICKET:-}" ]] || {
    echo "run-cell: must run under the seat broker:" >&2
    echo "  scripts/seat-lock.sh with bench video-compare --no-preflight -- $0 ..." >&2
    exit 2
}
case "$CLIP" in
    h264) CLIP_FILE=$CLIP_H264 ;;
    hevc) CLIP_FILE=$CLIP_HEVC ;;
    *) echo "run-cell: unknown clip '$CLIP' (h264|hevc)" >&2; exit 2 ;;
esac
[[ -s "$CLIP_FILE" ]] || { echo "run-cell: clip missing: $CLIP_FILE" >&2; exit 2; }

mkdir -p "$OUT"
CELL_DIR=$OUT
PLAYER_LOG="$OUT/player.log"
say() { printf '%s\n' "cell: $*" >&2; }

WIN=() # window rect, filled when mapped

cleanup() {
    [[ -n "${PLAYER_PID:-}" ]] && kill "$PLAYER_PID" 2>/dev/null
    if [[ -n "${UINPUT_PID:-}" ]]; then
        sudo -n kill "$UINPUT_PID" 2>/dev/null
    fi
}
trap cleanup EXIT

COMP_PID=$(find_compositor_pid || true)
say "compositor pid=${COMP_PID:-none} ticket=${LUMEN_SEAT_TICKET}"
"$CTL" --json outputs > "$OUT/outputs.json" 2>/dev/null || true
SCALE=$(output_scale); [[ -n "$SCALE" ]] || SCALE=2
OUT_PX=($(output_px)); [[ -n "${OUT_PX[0]:-}" ]] || OUT_PX=(3200 1800)
say "scale=$SCALE output=${OUT_PX[0]}x${OUT_PX[1]}"

SOCK="$XDG_RUNTIME_DIR/vb-$PLAYER-$REP.sock"
rm -f "$SOCK"

# ── launch ────────────────────────────────────────────────────────────────────
case "$PLAYER" in
    lumen-video)
        PLAYER_BIN="$BENCH_ROOT/build/test/lumen-video"
        [[ -x "$PLAYER_BIN" ]] || { say "FAIL $PLAYER_BIN missing"; exit 2; }
        env LUMEN_LOG=debug "$PLAYER_BIN" "$CLIP_FILE" > "$PLAYER_LOG" 2>&1 &
        ;;
    mpv-gpunext)
        mpv --no-config --vo=gpu-next --gpu-context=wayland --hwdec=auto \
            --autofit=800x450 --input-ipc-server="$SOCK" \
            --log-file="$OUT/mpv.log" "$CLIP_FILE" > "$PLAYER_LOG" 2>&1 &
        ;;
    mpv-dmabuf)
        mpv --no-config --vo=dmabuf-wayland --hwdec=auto \
            --autofit=800x450 --input-ipc-server="$SOCK" \
            --log-file="$OUT/mpv.log" "$CLIP_FILE" > "$PLAYER_LOG" 2>&1 &
        ;;
    vlc)
        # -I dummy: the RC interface consumes stdin on this host and the input
        # pipeline then EOFs at first prefill (host-level VLC breakage, root-
        # caused in the evidence NOTE); dummy keeps the file input alive.
        # MPRIS over the session bus is the control path (pause/position/quit).
        vlc -I dummy --stop-time 75 --play-and-exit \
            --width 1600 --height 900 -vv --log-file="$OUT/vlc.log" \
            "$CLIP_FILE" > "$PLAYER_LOG" 2>&1 &
        ;;
    *) echo "run-cell: unknown player '$PLAYER'" >&2; exit 2 ;;
esac
PLAYER_PID=$!
say "player=$PLAYER pid=$PLAYER_PID clip=$CLIP rep=$REP"
T0_NS=$(date +%s%N)

player_alive() { kill -0 "$PLAYER_PID" 2>/dev/null; }

# ── mpv IPC ───────────────────────────────────────────────────────────────────
if [[ "$PLAYER" == mpv-* ]]; then
    mpv_get() { # PROP -> reply data or ""
        python3 -I - "$SOCK" "$1" <<'PYEOF'
import json, socket, sys
try:
    s = socket.socket(socket.AF_UNIX); s.settimeout(2.0); s.connect(sys.argv[1])
    s.send((json.dumps({"command": ["get_property", sys.argv[2]]}) + "\n").encode())
    buf = b""
    while b"\n" not in buf:
        d = s.recv(4096)
        if not d:
            break
        buf += d
    r = json.loads(buf.decode())
    print(r.get("data") if r.get("error") == "success" else "")
except Exception:
    print("")
PYEOF
    fi
    mpv_cmd() { # json-array-of-args
        python3 -I - "$SOCK" "$1" <<'PYEOF'
import json, socket, sys
try:
    s = socket.socket(socket.AF_UNIX); s.settimeout(2.0); s.connect(sys.argv[1])
    s.send((json.dumps({"command": json.loads(sys.argv[2])}) + "\n").encode())
    s.recv(4096)
except Exception:
    pass
PYEOF
    fi
fi

# ── vlc MPRIS (session bus) ───────────────────────────────────────────────────
if [[ "$PLAYER" == vlc ]]; then
    export DBUS_SESSION_BUS_ADDRESS="${DBUS_SESSION_BUS_ADDRESS:-unix:path=$XDG_RUNTIME_DIR/bus}"
    mpris_name() {
        gdbus call --session --dest org.freedesktop.DBus \
            --object-path /org/freedesktop/DBus \
            --method org.freedesktop.DBus.ListNames 2>/dev/null \
            | tr ',' '\n' | grep -o "org.mpris.MediaPlayer2.vlc[^']*" | head -1
    }
    vlc_mpris() { # METHOD [args...]
        local n; n=$(mpris_name)
        [[ -n "$n" ]] || return 1
        gdbus call --session --dest "$n" --object-path /org/mpris/MediaPlayer2 \
            --method "org.mpris.MediaPlayer2.Player.$1" "${@:2}" 2>>"$CELL_DIR/mpris.log"
    }
    vlc_pos_us() { # paused Position (µs) -> seconds float
        local n; n=$(mpris_name)
        [[ -n "$n" ]] || { echo ""; return; }
        gdbus call --session --dest "$n" --object-path /org/mpris/MediaPlayer2 \
            --method org.freedesktop.DBus.Properties.Get \
            org.mpris.MediaPlayer2.Player Position 2>>"$CELL_DIR/mpris.log" \
            | grep -oE '[0-9]+' | head -1 | awk '{printf "%.3f", $1/1000000}'
    }
fi

# ── wait for the window (or the player's early death) ────────────────────────
MAPPED=""
for _ in $(seq 1 40); do
    sleep 0.5
    if ! player_alive; then
        wait "$PLAYER_PID" 2>/dev/null; RC=$?
        say "FAIL player exited during startup rc=$RC"
        python3 - "$OUT" "$PLAYER" "$CLIP" "$REP" "$RC" "$T0_NS" <<'PYEOF'
import json, sys
out, player, clip, rep, rc, t0 = sys.argv[1:6]
json.dump({"player": player, "clip": clip, "rep": int(rep), "verdict": "startup-failed",
           "exit_code": int(rc), "t0_ns": int(t0),
           "window": None, "scale": None}, open(out + "/cell.json", "w"), indent=1)
PYEOF
        exit 0
    fi
    W=$(window_by_pid "$PLAYER_PID")
    if [[ -n "$W" ]]; then
        MAPPED=$W
        break
    fi
done
[[ -n "$MAPPED" ]] || {
    say "FAIL window never mapped (player alive, pid $PLAYER_PID) — killing"
    kill "$PLAYER_PID" 2>/dev/null
    python3 - "$OUT" "$PLAYER" "$CLIP" "$REP" "$T0_NS" <<'PYEOF'
import json, sys
out, player, clip, rep, t0 = sys.argv[1:6]
json.dump({"player": player, "clip": clip, "rep": int(rep), "verdict": "no-window",
           "exit_code": None, "t0_ns": int(t0), "window": None, "scale": None},
          open(out + "/cell.json", "w"), indent=1)
PYEOF
    exit 0
}
read -r WX WY WW WH WID WFOC <<< "$MAPPED"
say "window id=$WID at ${WX},${WY} ${WW}x${WH} focused=$WFOC"

# lumen-video's window is not size-settable (no flag by design); snap it to a
# quarter of the output (800x450 logical → 1600x900 physical buffer) so every
# player downscales the 1080p source by the same factor. The snap actions hit
# the focused window — the focused-window assertion guards the owner's windows.
if [[ "$PLAYER" == lumen-video ]] && [[ "$WFOC" == 1 ]]; then
    "$CTL" action window.snap-left > "$CELL_DIR/snap1.txt" 2>&1
    sleep 0.8
    W=$(window_by_pid "$PLAYER_PID"); read -r WX WY WW WH _ <<< "$W"
    say "after snap-left: ${WX},${WY} ${WW}x${WH}"
    if (( WW > WH )); then   # still a half (800x900): quarter needs snap-up
        "$CTL" action window.snap-up > "$CELL_DIR/snap2.txt" 2>&1
        sleep 0.8
        W=$(window_by_pid "$PLAYER_PID"); read -r WX WY WW WH _ <<< "$W"
        say "after snap-up: ${WX},${WY} ${WW}x${WH}"
    fi
fi
"$CTL" --json windows > "$OUT/windows-mapped.json" 2>/dev/null || true

# ── settle, then the 60 s steady-state sampling window ────────────────────────
sleep 6
if ! player_alive; then
    wait "$PLAYER_PID" 2>/dev/null; RC=$?
    say "FAIL player died during settle rc=$RC"
    python3 - "$OUT" "$PLAYER" "$CLIP" "$REP" "$RC" "$T0_NS" <<'PYEOF'
import json, sys
out, player, clip, rep, rc, t0 = sys.argv[1:6]
json.dump({"player": player, "clip": clip, "rep": int(rep), "verdict": "died-in-settle",
           "exit_code": int(rc), "t0_ns": int(t0), "window": None, "scale": None},
          open(out + "/cell.json", "w"), indent=1)
PYEOF
    exit 0
fi

CPU_CSV="$OUT/cpu.csv"
echo "t_s,cpu_pct,rssanon_kb,pss_kb,comp_cpu_pct,drop_vo,drop_dec,pos_s,fps" > "$CPU_CSV"

prev_ticks=""; prev_comp=""; drops_vo=""; drops_dec=""; pos_s=""; fps_s=""
T_START_NS=$(date +%s%N)
sample_drops() {
    case "$PLAYER" in
        mpv-*)
            drops_vo=$(mpv_get drop-frame-count)
            drops_dec=$(mpv_get decoder-frame-drop-count)
            pos_s=$(mpv_get time-pos)
            fps_s=$(mpv_get estimated-vf-fps)
            ;;
        lumen-video)
            # the grep-stable 1 Hz stats line: drop=<vo>+<decoder>, t=, fps=
            local last
            last=$(grep -oE 't=[0-9.]+s/[^ ]* hwdec=[^ ]* drop=[0-9]+\+[0-9]+ fps=[0-9.]+' \
                "$PLAYER_LOG" 2>/dev/null | tail -1)
            if [[ -n "$last" ]]; then
                drops_vo=$(sed -E 's/.*drop=([0-9]+)\+[0-9]+.*/\1/' <<<"$last")
                drops_dec=$(sed -E 's/.*drop=[0-9]+\+([0-9]+).*/\1/' <<<"$last")
                pos_s=$(sed -E 's/^t=([0-9.]+)s.*/\1/' <<<"$last")
                fps_s=$(sed -E 's/.*fps=([0-9.]+)$/\1/' <<<"$last")
            fi
            ;;
        vlc) : ;; # no per-second counter; the -vv log is the post-run evidence
    esac
}

for i in $(seq 0 59); do
    now_ns=$(date +%s%N)
    ticks=$(cpu_ticks "$PLAYER_PID"); [[ -n "$ticks" ]] || ticks="0 0"
    comp_ticks=$(cpu_ticks "$COMP_PID" 2>/dev/null); [[ -n "$comp_ticks" ]] || comp_ticks="0 0"
    rss=$(rssanon_kb "$PLAYER_PID"); pss=$(pss_kb "$PLAYER_PID")
    if (( i % 5 == 0 )); then sample_drops; fi
    pct=""; cpct=""
    if [[ -n "$prev_ticks" ]]; then
        read -r pu ps_ <<<"$ticks"; read -r qu qs <<<"$prev_ticks"
        read -r cu cs <<<"$comp_ticks"; read -r du ds <<<"$prev_comp"
        pct=$(python3 -I -c "print(f'{(($pu-$qu)+($ps_-$qs))*100/$CLK_TCK:.2f}')")
        cpct=$(python3 -I -c "print(f'{(($cu-$du)+($cs-$ds))*100/$CLK_TCK:.2f}')")
    else
        pct="0.00"; cpct="0.00"
    fi
    rss=${rss:-0}; pss=${pss:-0}
    echo "$i,$pct,$rss,$pss,$cpct,${drops_vo:-},${drops_dec:-},${pos_s:-},${fps_s:-}" >> "$CPU_CSV"
    prev_ticks="$ticks"; prev_comp="$comp_ticks"
    # pace the loop to 1 s
    (( i < 59 )) && sleep 1
done
T_END_NS=$(date +%s%N)
say "sampling window done ($(( (T_END_NS - T_START_NS) / 1000000000 )) s)"

# ── pause ─────────────────────────────────────────────────────────────────────
POS_FROZEN=""
case "$PLAYER" in
    lumen-video)
        ensure_inject_pointer || { say "FAIL no inject pointer — grabbing without pause"; }
        if pointer_is_inject; then
            BAR_Y=$(( WY + WH - 28 )); PLAY_X=$(( WX + 55 ))
            inject_click "$PLAY_X" "$BAR_Y"
            sleep 1.2
            grep -qF 'paused (mpv)' "$PLAYER_LOG" && say "paused via overlay click" \
                || say "WARN pause click not confirmed in the log"
        fi
        # the frozen position: the stats line printed after the pause (1 Hz,
        # 0.1 s resolution — the SSIM scorer searches ±0.25 s around it)
        local_line=$(grep -oE 't=[0-9.]+s/[^ ]* hwdec=[^ ]* drop=[0-9]+\+[0-9]+ fps=[0-9.]+' \
            "$PLAYER_LOG" | tail -1)
        POS_FROZEN=$(sed -E 's/^t=([0-9.]+)s.*/\1/' <<<"$local_line")
        ;;
    mpv-*)
        mpv_cmd '["set_property", "pause", true]'
        sleep 0.8
        POS_FROZEN=$(mpv_get time-pos)
        say "paused via IPC pos=$POS_FROZEN"
        ;;
    vlc)
        vlc_mpris Pause >/dev/null 2>&1
        sleep 0.8
        POS_FROZEN=$(vlc_pos_us)
        say "paused via MPRIS pos=${POS_FROZEN:-?}"
        ;;
esac
say "frozen position=${POS_FROZEN:-unknown}"

# ── windowed grab (the scaled-window quality sample) ──────────────────────────
GRAB_WIN="$OUT/grab-window.png"
GRAB_WIN_NS=$(date +%s%N)
if grim -o eDP-1 "$GRAB_WIN" 2>>"$CELL_DIR/grim.log"; then
    say "windowed grab ok ($(date +%H:%M:%S.%3N))"
else
    say "WARN windowed grab failed (see grim.log)"
fi

# ── fullscreen via the compositor action, then the cross-check grab ──────────
if assert_our_window_focused "$PLAYER_PID"; then
    "$CTL" action window.fullscreen-toggle > "$CELL_DIR/fs-action.txt" 2>&1 \
        && say "fullscreen-toggle issued" || say "WARN fullscreen-toggle failed"
    sleep 2
    "$CTL" --json windows > "$OUT/windows-full.json" 2>/dev/null || true
    GRAB_FULL="$OUT/grab-full.png"
    if grim -o eDP-1 "$GRAB_FULL" 2>>"$CELL_DIR/grim.log"; then
        say "fullscreen grab ok ($(date +%H:%M:%S.%3N))"
    else
        say "WARN fullscreen grab failed"
    fi
else
    say "SKIP fullscreen: our window is not focused (never touch the owner's)"
fi

# ── quit ──────────────────────────────────────────────────────────────────────
RC=""
case "$PLAYER" in
    lumen-video)
        if assert_our_window_focused "$PLAYER_PID"; then
            "$CTL" action window.close > "$CELL_DIR/close-action.txt" 2>&1
        else
            say "WARN our window not focused at quit — SIGTERM instead of window.close"
        fi
        deadline=$(( $(date +%s) + 15 ))
        while player_alive && (( $(date +%s) < deadline )); do sleep 1; done
        player_alive && { kill "$PLAYER_PID" 2>/dev/null; sleep 1; RC=124; } \
            || { wait "$PLAYER_PID" 2>/dev/null; RC=$?; }
        ;;
    mpv-*)
        mpv_cmd '["quit"]'
        deadline=$(( $(date +%s) + 10 ))
        while player_alive && (( $(date +%s) < deadline )); do sleep 0.5; done
        player_alive && { kill "$PLAYER_PID" 2>/dev/null; sleep 1; RC=124; } \
            || { wait "$PLAYER_PID" 2>/dev/null; RC=$?; }
        ;;
    vlc)
        vlc_mpris Quit >/dev/null 2>&1
        deadline=$(( $(date +%s) + 10 ))
        while player_alive && (( $(date +%s) < deadline )); do sleep 0.5; done
        player_alive && { kill "$PLAYER_PID" 2>/dev/null; sleep 1; RC=124; } \
            || { wait "$PLAYER_PID" 2>/dev/null; RC=$?; }
        ;;
esac
PLAYER_PID=""
say "player exit=${RC:-?}"

# ── cell metadata ─────────────────────────────────────────────────────────────
HWDEC_SEEN=""
case "$PLAYER" in
    lumen-video) HWDEC_SEEN=$(grep -oE 'hwdec active: .*' "$PLAYER_LOG" | tail -1) ;;
    mpv-*)       HWDEC_SEEN=$(grep -oE 'Using hardware decoding \([^)]*\)|Using software decoding' \
                        "$OUT/mpv.log" 2>/dev/null | tail -1) ;;
    vlc)         HWDEC_SEEN=$(grep -oiE 'using [A-Za-z0-9_]* decoder|avcodec|vaapi' \
                        "$OUT/vlc.log" 2>/dev/null | sort -u | tr '\n' ' ') ;;
esac
DROPS_FINAL=""
case "$PLAYER" in
    mpv-*) DROPS_FINAL="$(mpv_get drop-frame-count 2>/dev/null || true)" ;;
esac

python3 - "$OUT" "$PLAYER" "$CLIP" "$REP" "${RC:-}" "$T0_NS" "$T_START_NS" "$T_END_NS" \
    "$SCALE" "$WX" "$WY" "$WW" "$WH" "${POS_FROZEN:-}" "${HWDEC_SEEN:-}" \
    "$GRAB_WIN_NS" "${OUT_PX[0]}" "${OUT_PX[1]}" <<'PYEOF'
import json, sys
(out, player, clip, rep, rc, t0, ts, te, scale, wx, wy, ww, wh, pos, hwdec,
 gwns, opx, opy) = sys.argv[1:18]
def num(v):
    try:
        return float(v)
    except (TypeError, ValueError):
        return None
json.dump({
    "player": player, "clip": clip, "rep": int(rep),
    "verdict": "played" if rc not in ("", "124", None) or rc == "0" else "run-ended",
    "exit_code": num(rc),
    "t0_ns": int(t0), "window_start_ns": int(ts), "window_end_ns": int(te),
    "grab_window_ns": int(gwns),
    "window": {"x": num(wx), "y": num(wy), "w": num(ww), "h": num(wh)},
    "scale": num(scale), "output_px": [num(opx), num(opy)],
    "frozen_pos_s": num(pos), "hwdec_seen": hwdec,
}, open(out + "/cell.json", "w"), indent=1)
PYEOF
say "cell done"
exit 0
