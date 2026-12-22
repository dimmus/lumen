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
# fullscreen grab while PLAYING → pause → windowed grab at the exact frozen
# position → quit. Evidence lands in outdir: run.log (the broker's acquired
# line is written by the CALLER's redirect), cpu.csv, player logs, window
# JSONs, the grabs, cell.json.
#
# Fullscreen is CLIENT-initiated everywhere (mpv IPC, VLC MPRIS,
# lumen-video's own overlay button): the compositor's window.fullscreen-toggle
# ACTION was measured to corrupt the output on this build — flat black grabs
# for lumen-video (7/7) and a ghosted framebuffer for mpv (two title bars, no
# desktop, no video) — while the same transitions through the clients render
# fine (the smoke's fullscreen screenshot; diag-grab A/B). See
# notes/grab-protocol.
#
# lumen-video runs in TWO launches per cell: phase 1 windowed (the 60 s
# sampling window, the pause click, the windowed grab, the close), phase 2
# fullscreen (the overlay's Fullscreen button, the fs grab, the close). One
# run cannot hold both grabs: leaving fullscreen needs a second click on the
# fullscreen control, and the measured once-per-control anomaly makes that
# click inert. mpv/vlc do both grabs in one launch (their fullscreen toggles
# are IPC/MPRIS calls, not clicks).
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

cleanup() {
    : > "$CELL_DIR/.stop-wiggle" 2>/dev/null || true
    for p in ${PLAYER_PIDS:-}; do kill "$p" 2>/dev/null; done
    if [[ -n "${UINPUT_PID:-}" ]]; then
        sudo -n kill "$UINPUT_PID" 2>/dev/null
    fi
}
trap cleanup EXIT
rm -f "$CELL_DIR/.stop-wiggle"
PLAYER_PIDS=""

COMP_PID=$(find_compositor_pid || true)
say "compositor pid=${COMP_PID:-none} ticket=${LUMEN_SEAT_TICKET}"
"$CTL" --json outputs > "$OUT/outputs.json" 2>/dev/null || true
SCALE=$(output_scale); [[ -n "$SCALE" ]] || SCALE=2
OUT_PX=($(output_px)); [[ -n "${OUT_PX[0]:-}" ]] || OUT_PX=(3200 1800)
say "scale=$SCALE output=${OUT_PX[0]}x${OUT_PX[1]}"

SOCK="$XDG_RUNTIME_DIR/vb-$PLAYER-$REP.sock"
rm -f "$SOCK"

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
    }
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
    }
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
    vlc_set_fullscreen() { # true|false — MPRIS Player.Fullscreen property
        local n; n=$(mpris_name)
        [[ -n "$n" ]] || return 1
        gdbus call --session --dest "$n" --object-path /org/mpris/MediaPlayer2 \
            --method org.freedesktop.DBus.Properties.Set \
            org.mpris.MediaPlayer2.Player Fullscreen "<$1>" 2>>"$CELL_DIR/mpris.log"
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

player_alive() { # PID
    kill -0 "$1" 2>/dev/null
}

# ── grabs: the paused/idle compositor produces no frames, and a screencopy
#    client waits forever for the next one (the probe cell's hung grim) — a
#    1 px cursor wiggle every 400 ms keeps damage flowing until we stop it. ────
start_wiggler() {
    if ensure_inject_pointer && pointer_is_inject; then
        (
            d=1
            while [[ ! -f "$CELL_DIR/.stop-wiggle" ]]; do
                sudo -n python3 -I "$BENCH_ROOT/scripts/inject-input.py" \
                    --pointer "$POINTER_DEV" --keyboard "${KEYBOARD_DEV:-}" \
                    --output 3200x1800 --tag video-bench \
                    move "$d" 0 >> "$CELL_DIR/inject.log" 2>&1 || true
                d=$(( -d ))
                sleep 0.4
            done
        ) &
        WIGGLER_PID=$!
        WIGGLING=1
    else
        say "WARN no inject pointer — grabs may hang without cursor damage"
        WIGGLING=0
    fi
}
stop_wiggler() {
    if [[ "${WIGGLING:-0}" == 1 ]]; then
        : > "$CELL_DIR/.stop-wiggle"
        wait "${WIGGLER_PID:-}" 2>/dev/null
        WIGGLING=0
    fi
}
grab_full_output() { # NAME — wiggle-damaged, timeout-guarded; sets GRAB_NS
    start_wiggler
    GRAB_NS=$(date +%s%N)
    if timeout 10 grim -o eDP-1 "$OUT/$1.png" 2>>"$CELL_DIR/grim.log"; then
        say "$1 ok ($(date +%H:%M:%S.%3N))"
    else
        say "WARN $1 failed (see grim.log)"
    fi
    stop_wiggle
}

fs_pos_advance() { # POS SAMPLE_NS GRAB_NS — playing at 1x, advance by elapsed
    python3 -I - "$1" "$2" "$3" <<'PYEOF'
import sys
try:
    pos, s, g = float(sys.argv[1]), int(sys.argv[2]), int(sys.argv[3])
    print(f"{pos + (g - s) / 1e9:.3f}")
except (TypeError, ValueError):
    print("")
PYEOF
}

# ── player launch (per phase; pids tracked for cleanup) ───────────────────────
launch_player() {
    case "$PLAYER" in
        lumen-video)
            env LUMEN_LOG=debug "$BENCH_ROOT/build/test/lumen-video" "$CLIP_FILE" \
                >> "$PLAYER_LOG" 2>&1 &
            ;;
        mpv-gpunext)
            mpv --no-config --vo=gpu-next --gpu-context=wayland --hwdec=auto --osc=no \
                --autofit=1600x900 --input-ipc-server="$SOCK" \
                --log-file="$OUT/mpv.log" "$CLIP_FILE" >> "$PLAYER_LOG" 2>&1 &
            ;;
        mpv-dmabuf)
            mpv --no-config --vo=dmabuf-wayland --hwdec=auto --osc=no \
                --autofit=1600x900 --input-ipc-server="$SOCK" \
                --log-file="$OUT/mpv.log" "$CLIP_FILE" >> "$PLAYER_LOG" 2>&1 &
            ;;
        vlc)
            # -I dummy: the RC interface consumes stdin on this host and the
            # input pipeline then EOFs at first prefill (host-level VLC
            # breakage, root-caused in the evidence NOTE); dummy keeps the
            # file input alive. -vv on stdout: this VLC build rejects
            # --log-file ("unknown option", measured).
            vlc -I dummy --stop-time 75 --play-and-exit \
                --width 1600 --height 900 -vv \
                "$CLIP_FILE" >> "$PLAYER_LOG" 2>&1 &
            ;;
        *) echo "run-cell: unknown player '$PLAYER'" >&2; exit 2 ;;
    esac
    LAUNCHED_PID=$!
    PLAYER_PIDS="$PLAYER_PIDS $LAUNCHED_PID"
}

wait_mapped() { # PID -> MAPPED="x y w h id focused"
    MAPPED=""
    for _ in $(seq 1 40); do
        sleep 0.5
        player_alive "$1" || return 1
        MAPPED=$(window_by_pid "$1")
        [[ -n "$MAPPED" ]] && return 0
    done
    return 1
}

write_cell_json() { # RC
    python3 - "$OUT" "$PLAYER" "$CLIP" "$REP" "${1:-}" "$T0_NS" "$T_START_NS" "$T_END_NS" \
        "$SCALE" "$WX" "$WY" "$WW" "$WH" "${POS_FROZEN:-}" "${HWDEC_SEEN:-}" \
        "$GRAB_WIN_NS" "${OUT_PX[0]}" "${OUT_PX[1]}" "${FS_POS_S:-}" <<'PYEOF'
import json, sys
(out, player, clip, rep, rc, t0, ts, te, scale, wx, wy, ww, wh, pos, hwdec,
 gwns, opx, opy, fs_pos) = sys.argv[1:20]
def num(v):
    try:
        return float(v)
    except (TypeError, ValueError):
        return None
verdict = "ok" if rc == "0" else ("killed-timeout" if rc == "124" else f"exit-{rc}" if rc else "run-ended")
json.dump({
    "player": player, "clip": clip, "rep": int(rep),
    "verdict": verdict,
    "exit_code": num(rc),
    "t0_ns": int(t0), "window_start_ns": int(ts), "window_end_ns": int(te),
    "grab_window_ns": int(gwns),
    "window": {"x": num(wx), "y": num(wy), "w": num(ww), "h": num(wh)},
    "scale": num(scale), "output_px": [num(opx), num(opy)],
    "frozen_pos_s": num(pos), "fs_pos_s": num(fs_pos), "hwdec_seen": hwdec,
}, open(out + "/cell.json", "w"), indent=1)
PYEOF
}

quit_player() { # PID — each player's control path; sets RC
    RC=""
    case "$PLAYER" in
        lumen-video)
            if assert_our_window_focused "$1"; then
                "$CTL" action window.close > "$CELL_DIR/close-action.txt" 2>&1
            else
                say "WARN our window not focused at quit — SIGTERM instead of window.close"
            fi
            deadline=$(( $(date +%s) + 15 ))
            while player_alive "$1" && (( $(date +%s) < deadline )); do sleep 1; done
            player_alive "$1" && { kill "$1" 2>/dev/null; sleep 1; RC=124; } \
                || { wait "$1" 2>/dev/null; RC=$?; }
            ;;
        mpv-*)
            mpv_cmd '["quit"]'
            deadline=$(( $(date +%s) + 10 ))
            while player_alive "$1" && (( $(date +%s) < deadline )); do sleep 0.5; done
            player_alive "$1" && { kill "$1" 2>/dev/null; sleep 1; RC=124; } \
                || { wait "$1" 2>/dev/null; RC=$?; }
            ;;
        vlc)
            vlc_mpris Quit >/dev/null 2>&1
            deadline=$(( $(date +%s) + 10 ))
            while player_alive "$1" && (( $(date +%s) < deadline )); do sleep 0.5; done
            player_alive "$1" && { kill "$1" 2>/dev/null; sleep 1; RC=124; } \
                || { wait "$1" 2>/dev/null; RC=$?; }
            ;;
    esac
}

record_failure() { # VERDICT RC
    python3 - "$OUT" "$PLAYER" "$CLIP" "$REP" "${2:-}" "$T0_NS" "$1" <<'PYEOF'
import json, sys
out, player, clip, rep, rc, t0, verdict = sys.argv[1:8]
json.dump({"player": player, "clip": clip, "rep": int(rep), "verdict": verdict,
           "exit_code": int(rc) if rc else None, "t0_ns": int(t0),
           "window": None, "scale": None}, open(out + "/cell.json", "w"), indent=1)
PYEOF
}

T0_NS=$(date +%s%N)

# ═════════════════════ phase 1: windowed (all players) ═══════════════════════
launch_player
PLAYER_PID=$LAUNCHED_PID
say "player=$PLAYER pid=$PLAYER_PID clip=$CLIP rep=$REP (phase 1: windowed)"

if ! wait_mapped "$PLAYER_PID"; then
    if player_alive "$PLAYER_PID"; then
        say "FAIL window never mapped (player alive, pid $PLAYER_PID) — killing"
        kill "$PLAYER_PID" 2>/dev/null
        record_failure no-window
    else
        wait "$PLAYER_PID" 2>/dev/null; RC=$?
        say "FAIL player exited during startup rc=$RC"
        record_failure startup-failed "$RC"
    fi
    exit 0
fi
read -r WX WY WW WH WID WFOC <<< "$MAPPED"
say "window id=$WID at ${WX},${WY} ${WW}x${WH} focused=$WFOC"
# lumen-video keeps its default centered 960x540: the snap actions TILE the
# window into the workspace layout (measured: snap-left → 960x830, "tiled"),
# and a tiled window's control bar can sit under the shell's bottom panel,
# which eats the pause click (measured: the click's press+release reached the
# wire but the client's cumulative button count stayed 0). mpv/vlc get a
# smaller window (1600x900 physical buffer = a real downscale of the 1080p
# source); the scorer scales each reference to the player's own grab, and the
# report states the sizes. lumen-video has no size flag by design.
"$CTL" --json windows > "$OUT/windows-mapped.json" 2>/dev/null || true

# ── settle, then the 60 s steady-state sampling window ────────────────────────
sleep 6
if ! player_alive "$PLAYER_PID"; then
    wait "$PLAYER_PID" 2>/dev/null; RC=$?
    say "FAIL player died during settle rc=$RC"
    record_failure died-in-settle "$RC"
    exit 0
fi

CPU_CSV="$OUT/cpu.csv"
echo "t_s,cpu_pct,rssanon_kb,pss_kb,comp_cpu_pct,drop_vo,drop_dec,pos_s,fps" > "$CPU_CSV"

prev_ticks=""; prev_comp=""; drops_vo=""; drops_dec=""; pos_s=""; fps_s=""
T_START_NS=$(date +%s%N)
sample_drops() {
    case "$PLAYER" in
        mpv-*)
            drops_vo=$(mpv_get frame-drop-count)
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
    ticks=$(cpu_ticks "$PLAYER_PID"); [[ -n "$ticks" ]] || ticks="0 0"
    comp_ticks=$(cpu_ticks "$COMP_PID" 2>/dev/null); [[ -n "$comp_ticks" ]] || comp_ticks="0 0"
    rss=$(rssanon_kb "$PLAYER_PID"); pss=$(pss_kb "$PLAYER_PID")
    # every 5th sample AND the last one, so the final csv row carries the
    # counters at the true end of the window (a pure %5 cadence last
    # refreshed at i=55 of 59)
    if (( i % 5 == 0 || i == 59 )); then sample_drops; fi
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

# ── the fullscreen grab FIRST, while PLAYING (client-initiated) ──────────────
FS_POS_S=""
if assert_our_window_focused "$PLAYER_PID"; then
    case "$PLAYER" in
        mpv-*)
            mpv_cmd '["set_property", "fullscreen", true]'
            sleep 2
            "$CTL" --json windows > "$OUT/windows-full.json" 2>/dev/null || true
            FS_SAMPLE_NS=$(date +%s%N)
            FS_POS_S=$(mpv_get time-pos)
            grab_full_output grab-full
            FS_POS_S=$(fs_pos_advance "$FS_POS_S" "$FS_SAMPLE_NS" "$GRAB_NS")
            say "fullscreen grab position estimate=${FS_POS_S:-unknown} (playing, ±1 s)"
            mpv_cmd '["set_property", "fullscreen", false]'
            sleep 1.5
            W=$(window_by_pid "$PLAYER_PID")
            [[ -n "$W" ]] && read -r WX WY WW WH WID _ <<< "$W"
            say "restored windowed: ${WX},${WY} ${WW}x${WH}"
            ;;
        vlc)
            vlc_set_fullscreen true
            sleep 2
            "$CTL" --json windows > "$OUT/windows-full.json" 2>/dev/null || true
            FS_SAMPLE_NS=$(date +%s%N)
            FS_POS_S=$(vlc_pos_us)
            grab_full_output grab-full
            FS_POS_S=$(fs_pos_advance "$FS_POS_S" "$FS_SAMPLE_NS" "$GRAB_NS")
            say "fullscreen grab position estimate=${FS_POS_S:-unknown} (playing, ±1 s)"
            vlc_set_fullscreen false
            sleep 1.5
            W=$(window_by_pid "$PLAYER_PID")
            [[ -n "$W" ]] && read -r WX WY WW WH WID _ <<< "$W"
            say "restored windowed: ${WX},${WY} ${WW}x${WH}"
            ;;
        lumen-video)
            : # phase 2 below (the overlay button; one launch per state)
            ;;
    esac
else
    say "SKIP fullscreen: our window is not focused (never touch the owner's)"
fi

# ── pause (windowed), then the windowed grab ──────────────────────────────────
POS_FROZEN=""
case "$PLAYER" in
    lumen-video)
        ensure_inject_pointer || { say "FAIL no inject pointer — grabbing without pause"; }
        if pointer_is_inject; then
            BAR_Y=$(( WY + WH - 28 )); PLAY_X=$(( WX + 55 ))
            inject_click "$PLAY_X" "$BAR_Y"
            sleep 1.2
            # one retry at a fresh spot: the measured once-per-control anomaly
            # makes a same-spot second click inert, a fresh one lands (smoke)
            if ! grep -qF 'paused (mpv)' "$PLAYER_LOG"; then
                say "pause click unconfirmed — retrying at a fresh position"
                inject_click "$(( PLAY_X + 9 ))" "$(( BAR_Y - 4 ))"
                sleep 1.2
            fi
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
        # frame-step commits the frozen frame: a paused mpv can leave the
        # surface black on the compositor (measured, 1 of 2 observed runs —
        # mpv re-renders but the commit races) — one explicit step makes the
        # commit deterministic, and the position is read AFTER the step.
        mpv_cmd '["frame-step"]'
        sleep 1
        POS_FROZEN=$(mpv_get time-pos)
        say "paused via IPC (+1 frame-step) pos=$POS_FROZEN"
        ;;
    vlc)
        vlc_mpris Pause >/dev/null 2>&1
        sleep 0.8
        POS_FROZEN=$(vlc_pos_us)
        say "paused via MPRIS pos=${POS_FROZEN:-?}"
        ;;
esac
say "frozen position=${POS_FROZEN:-unknown}"

grab_full_output grab-window
GRAB_WIN_NS=$GRAB_NS

# ── quit phase 1 ──────────────────────────────────────────────────────────────
quit_player "$PLAYER_PID"
RC1=$RC
say "phase 1 exit=${RC1:-?}"
HWDEC_SEEN=""
case "$PLAYER" in
    lumen-video) HWDEC_SEEN=$(grep -oE 'hwdec active: .*' "$PLAYER_LOG" | tail -1) ;;
    mpv-*)       HWDEC_SEEN=$(grep -oE 'Using hardware decoding \([^)]*\)|Using software decoding' \
                        "$OUT/mpv.log" 2>/dev/null | tail -1) ;;
    vlc)         HWDEC_SEEN=$(grep -oiE 'using [A-Za-z0-9_]* decoder|avcodec hw|vaapi' \
                        "$PLAYER_LOG" 2>/dev/null | sort -u | tr '\n' ' ') ;;
esac

# ═══════════ phase 2: lumen-video's fullscreen grab (second launch) ══════════
if [[ "$PLAYER" == lumen-video ]]; then
    sleep 2
    launch_player
    PLAYER_PID=$LAUNCHED_PID
    say "player pid=$PLAYER_PID (phase 2: fullscreen)"
    if wait_mapped "$PLAYER_PID"; then
        read -r WX2 WY2 WW2 WH2 _ _ <<< "$MAPPED"
        sleep 6   # settle: playback up and committing
        FS_POS_S=""
        ensure_inject_pointer || true
        if pointer_is_inject; then
            # the overlay's Fullscreen button — the smoke-proven first-click path
            BAR_Y2=$(( WY2 + WH2 - 28 )); FS_X2=$(( WX2 + WW2 - 60 ))
            inject_click "$FS_X2" "$BAR_Y2"
            sleep 2   # the tick resizes the video into the fullscreen configure
            if grep -qF 'fullscreen requested' "$PLAYER_LOG"; then
                say "fullscreen requested via overlay click"
                "$CTL" --json windows > "$OUT/windows-full.json" 2>/dev/null || true
                FS_SAMPLE_NS=$(date +%s%N)
                FS_POS_S=$(grep -oE 't=[0-9.]+s/' "$PLAYER_LOG" | tail -1 \
                    | sed -E 's/^t=([0-9.]+)s\/$/\1/')
                grab_full_output grab-full
                FS_POS_S=$(fs_pos_advance "$FS_POS_S" "$FS_SAMPLE_NS" "$GRAB_NS")
                say "fullscreen grab position estimate=${FS_POS_S:-unknown} (playing, ±1 s)"
            else
                say "WARN fullscreen click not confirmed — no fs grab"
            fi
        else
            say "WARN no inject pointer — phase 2 fullscreen grab skipped"
        fi
        # the clean exit: window.close in fullscreen (the smoke's proven path)
        quit_player "$PLAYER_PID"
        say "phase 2 exit=${RC:-?}"
    else
        say "WARN phase 2 window never mapped — killing"
        kill "$PLAYER_PID" 2>/dev/null
    fi
fi

write_cell_json "$RC1"
say "cell done"
exit 0
