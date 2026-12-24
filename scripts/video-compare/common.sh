#!/usr/bin/env bash
# Shared helpers for the video bench cells (sourced by run-cell.sh).
#
# The measured comparison: lumen-video vs mpv (gpu-next, dmabuf-wayland) vs vlc
# on the LIVE seat session (the compositor is the owner's running installed
# stack — the bench is a plain Wayland client workload on it). Everything here
# runs under a bench ticket acquired by the caller (scripts/seat-lock.sh with
# bench video-compare --no-preflight — the preflight's compositor check is for
# DRM-master jobs; this job JOINS the live session, the recorded precedent of
# the lumen-video-executable smokes).
set -u

BENCH_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
CTL="$BENCH_ROOT/build/test/lumen-ctl"
PROBE_HOME="${TMPDIR:-/var/tmp}/lumen-video-probe"
CLIP_H264="$PROBE_HOME/probe-h264-1080p60.mp4"
CLIP_HEVC="$PROBE_HOME/probe-hevc-1080p.mp4"

export WAYLAND_DISPLAY="${WAYLAND_DISPLAY:-lumen-0}"
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
export LUMEN_LOG="${LUMEN_LOG:-debug}"

# ── process sampling ──────────────────────────────────────────────────────────
CLK_TCK=$(getconf CLK_TCK)

# cpu_ticks PID -> "utime stime" (clock ticks since process start)
# /proc/PID/stat is "pid (comm) state ppid …": a comm with a space ("minimax-code
# ap") shifts every field after it, so awk's $14/$15 are not utime/stime for such
# a process. The times are the 12th and 13th fields after the LAST ") ".
cpu_ticks() {
    awk '{ line=$0; i=0; while ((j=index(line, ")")) > 0) { i=j; line=substr(line, j+1) }
          n=split(line, a, " "); if (n >= 13) print a[12], a[13] }' "/proc/$1/stat" 2>/dev/null
}

# rssanon_kb PID — RssAnon from /proc/PID/status ONLY. On this kernel status
# carries RssAnon but no Pss, while smaps_rollup carries Pss but no RssAnon
# (measured 2026-12-22; the card's premise) — so the pair needs both files.
rssanon_kb() {
    awk '/^RssAnon:/ {print $2}' "/proc/$1/status" 2>/dev/null
}

# pss_kb PID — Pss from /proc/PID/smaps_rollup (the kernel does not put Pss in
# status here; the ask's RssAnon+PSS pair is the union of the two files).
pss_kb() {
    awk '$1 == "Pss:" {print $2}' "/proc/$1/smaps_rollup" 2>/dev/null
}

# find_compositor_pid — the live session's compositor via /proc/*/comm (never
# pgrep -x: comm is 15-char truncated). One pid expected on this host.
find_compositor_pid() {
    for f in /proc/[0-9]*/comm; do
        if grep -q '^lumen-composito' "$f" 2>/dev/null; then
            printf '%s\n' "$(basename "$(dirname "$f")")"
            return 0
        fi
    done
    return 1
}

# ── windows (the compositor's control socket, worktree lumen-ctl) ────────────
# window_by_pid PID -> "x y w h id focused" (logical px) or ""
window_by_pid() {
    "$CTL" --json windows 2>/dev/null | python3 -I -c '
import json, sys
try:
    ws = json.load(sys.stdin)
except Exception:
    raise SystemExit
for w in ws:
    if w.get("pid") == int(sys.argv[1]):
        print(w.get("x", 0), w.get("y", 0), w.get("width", 0), w.get("height", 0),
              w.get("id", 0), 1 if w.get("focused") else 0)
        break
' "$1"
}

# output_scale / output_h — eDP-1's integer scale and pixel height
output_scale() {
    "$CTL" --json outputs 2>/dev/null | python3 -I -c '
import json, sys
o = json.load(sys.stdin)[0]
print(max(1, int(round(o["scale"]))))
' 2>/dev/null
}
output_px() {
    "$CTL" --json outputs 2>/dev/null | python3 -I -c '
import json, sys
o = json.load(sys.stdin)[0]
print(o["width"], o["height"])
' 2>/dev/null
}

# assert_our_window_focused PID — refuses to act on someone else's window:
# every compositor action below (fullscreen-toggle, window.close) hits the
# FOCUSED window, and the live session is the owner's desktop.
assert_our_window_focused() {
    local w
    w=$(window_by_pid "$1")
    [[ -n "$w" ]] || return 1
    [[ "${w##* }" == "1" ]] || return 1
}

# ── input injection (the smoke's proven procedure) ────────────────────────────
# ensure_inject_pointer — returns 0 with POINTER_DEV/KEYBOARD_DEV set, using a
# live uinput holder or starting one (/dev/uinput is root-only).
ensure_inject_pointer() {
    # shellcheck source=../inject-devices.sh
    source "$BENCH_ROOT/scripts/inject-devices.sh"
    POINTER_DEV="" KEYBOARD_DEV=""
    inject_pick_devices || true
    if ! pointer_is_inject; then
        sudo -n python3 -I "$BENCH_ROOT/scripts/uinput-mouse.py" --output 3200x1800 \
            >> "$CELL_DIR/uinput.log" 2>&1 &
        UINPUT_PID=$!
        sleep 1.5
        POINTER_DEV="" KEYBOARD_DEV=""
        inject_pick_devices || true
    fi
    pointer_is_inject
}

pointer_is_inject() {
    [[ -n "${POINTER_DEV:-}" && -c "$POINTER_DEV" ]] || return 1
    local hi lo id sys name
    hi=$(stat -c '%t' "$POINTER_DEV") lo=$(stat -c '%T' "$POINTER_DEV")
    id="$(( 16#$hi )):$(( 16#$lo ))"
    for sys in /sys/class/input/event*; do
        [[ "$id" == "$(cat "$sys/dev" 2>/dev/null)" ]] || continue
        name=$(cat "$(readlink -f "$sys")"/../name 2>/dev/null)
        [[ "$name" == "Lumen Inject Mouse" ]] && return 0
    done
    return 1
}

# inject_click X Y — logical px in, device px into the injector (scale applied).
inject_click() {
    local x=$1 y=$2
    sudo -n python3 -I "$BENCH_ROOT/scripts/inject-input.py" \
        --pointer "$POINTER_DEV" --keyboard "${KEYBOARD_DEV:-}" \
        --output 3200x1800 --tag video-bench \
        move "$(( x * SCALE ))" "$(( y * SCALE ))" >> "$CELL_DIR/inject.log" 2>&1
    sleep 0.4
    sudo -n python3 -I "$BENCH_ROOT/scripts/inject-input.py" \
        --pointer "$POINTER_DEV" --keyboard "${KEYBOARD_DEV:-}" \
        --output 3200x1800 --tag video-bench \
        button left click >> "$CELL_DIR/inject.log" 2>&1
    sleep 0.6
}
