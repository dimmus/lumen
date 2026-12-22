#!/usr/bin/env bash
# The launch/finish half of the phase-0 video-probe seat session — the
# task-specific counterpart of scripts/seat-session.sh's generic half.
#
# The phase-0 card says "join the owner's LIVE session"; tonight
# (2026-12-21, owner decision) the owner's desktop is stopped BY DESIGN so
# this run can use the seat, so this helper brings up the owner's INSTALLED
# /usr stack (the same /usr/bin binaries their login starts — never worktree
# code) inside their logind seat session, runs the probe against it, and
# restores the greeter. That is a recorded deviation from the card's stale
# live-session line (deviation.txt); the owner authorized it via the run's
# escalation channel with the constraints this script implements:
#
#   * brokered only: refuses without LUMEN_SEAT_TICKET (seat-lock.sh with
#     bench video-probe -- ...), precheck/postcheck via seat-session.sh
#   * real seat only: DRM master on seat0, never --virtual-outputs
#   * the compositor is exec'd INTO the dimmus seat session's cgroup
#     (run-desktop.sh --join-seat-session pattern) so logind grants input
#   * a uinput pointer + a periodic wake wiggle keep the session unblanked
#     for the ~12 min of probe playback (blank-after default is 600 s)
#   * stop restores the exact pre-probe state: compositor stopped, greeter
#     active on the seat again, VT back to the greeter
#
#   scripts/video-probe/live-session-run.sh start RUN_DIR
#   scripts/video-probe/live-session-run.sh stop  RUN_DIR
set -u

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
# Default: the owner's installed stack (the phase-0 shape). A run that verifies a
# WORKTREE stack against the seat — the acceptance half of a render-path task — sets
# LUMEN_PROBE_COMPOSITOR / LUMEN_PROBE_SHELL; the deviation note below records which
# stack ran so the evidence is self-describing.
COMP_BIN="${LUMEN_PROBE_COMPOSITOR:-/usr/bin/lumen-compositor}"
SHELL_BIN="${LUMEN_PROBE_SHELL:-/usr/bin/lumen-shell}"
SOCKET_NAME=lumen-0

usage() { sed -n '2,/^set -u$/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit "${1:-0}"; }
[[ $# -ge 2 ]] || usage 2
cmd=$1
RUN_DIR=$2
mkdir -p "$RUN_DIR"

[[ -n "${LUMEN_SEAT_TICKET:-}" ]] || {
  echo "live-session-run: must run under the seat broker:" >&2
  echo "  scripts/seat-lock.sh with bench video-probe -- $0 ..." >&2
  exit 2
}
[[ -x "$COMP_BIN" && -x "$SHELL_BIN" ]] || { echo "/usr stack missing" >&2; exit 2; }

uid=$(id -u)
seat_session() { # owner -> session id on seat0 owning a tty, or ""
  loginctl list-sessions --no-legend 2>/dev/null |
    awk -v u="$1" '$3 == u && $4 == "seat0" && $7 ~ /^tty/ {print $1; exit}'
}

say() { printf '%s\n' "live-session-run: $*" >&2; }

case "$cmd" in
  start)
    bash "$ROOT/scripts/seat-session.sh" precheck "$RUN_DIR" ||
      { say "precheck failed (compositor/smoke/load — see $RUN_DIR/precheck.txt)"; exit 2; }
    SEAT=$(seat_session dimmus)
    [[ -n "$SEAT" ]] || { say "no dimmus seat0 tty session to join"; exit 2; }
    TTY=$(loginctl show-session "$SEAT" -p TTY --value)
    VT=${TTY#tty}
    SEAT_SCOPE="/sys/fs/cgroup/user.slice/user-$uid.slice/session-$SEAT.scope"
    [[ -e "$SEAT_SCOPE/cgroup.procs" ]] || { say "no cgroup at $SEAT_SCOPE"; exit 2; }
    GREETER=$(seat_session lumen-dm)
    [[ -n "$GREETER" ]] || { say "no lumen-dm greeter session to restore later"; exit 2; }
    printf 'seat_session=%s tty=%s scope=%s greeter_session=%s\n' "$SEAT" "$TTY" "$SEAT_SCOPE" "$GREETER" >"$RUN_DIR/session.txt"

    {
      if [[ -n "${LUMEN_PROBE_COMPOSITOR:-}${LUMEN_PROBE_SHELL:-}" ]]; then
        echo "COMPOSITOR UNDER TEST (the task's acceptance run, not the phase-0 deviation):"
        echo "this run verifies the WORKTREE stack against the seat —"
        echo "  compositor: $COMP_BIN"
        echo "  shell:      $SHELL_BIN"
        echo "Same constraints as the phase-0 run: brokered bench ticket, real seat0 DRM"
        echo "master, exec'd into the dimmus seat session's cgroup (session $SEAT, $TTY),"
        echo "greeter restored on stop. The probe CLIENT is the worktree build."
      else
        echo "DEVIATION from the phase-0 card (owner-authorized via escalation, 2026-12-21):"
        echo "the card's 'join the owner's LIVE session' line predates the owner freeing the"
        echo "seat for this run — no live session exists by design. This evidence comes from"
        echo "the owner's INSTALLED /usr stack (lumen-compositor/lumen-shell from /usr/bin,"
        echo "their login's own binaries, rebuilt+installed 2026-12-21) on the real seat"
        echo "(session $SEAT, $TTY), exec'd into the session cgroup; the probe CLIENT is the"
        echo "worktree build. Constraints honored: brokered bench ticket, real seat0 DRM"
        echo "master, greeter restored on stop."
      fi
    } >"$RUN_DIR/deviation.txt"

    sudo -n loginctl activate "$SEAT" || { say "loginctl activate $SEAT failed"; exit 2; }
    sudo -n chvt "$VT" 2>/dev/null || true

    # uinput pointer (kept open — closing the fd destroys the device) + wake
    # wiggler so blank-after-600s cannot stall the ~12 min of playback. A
    # re-start on the same RUN_DIR must clear stop's flag, or the wiggler's
    # loop condition is false from the first check and nothing wiggles.
    rm -f "$RUN_DIR/stop-wiggle"
    sudo -n python3 "$ROOT/scripts/uinput-mouse.py" --output 3200x1800 \
      >"$RUN_DIR/uinput.log" 2>&1 &
    echo $! >"$RUN_DIR/uinput.pid"
    sleep 0.5
    (
      while [[ ! -f "$RUN_DIR/stop-wiggle" ]]; do
        sudo -n python3 "$ROOT/scripts/inject-input.py" rel 6 0 \
          --count 2 --interval-ms 10 >>"$RUN_DIR/wiggle.log" 2>&1 || true
        sleep 240
      done
    ) &
    echo $! >"$RUN_DIR/wiggler.pid"

    # The compositor must be a child of the seat session's cgroup for logind's
    # input grants: move the launcher into the scope, then exec the /usr stack.
    bash -c 'echo $$ | sudo -n tee "$1/cgroup.procs" >/dev/null && shift &&
      exec env LUMEN_LOG="$1" "${@:2}"' \
      _ "$SEAT_SCOPE" info "$COMP_BIN" "$SOCKET_NAME" --shell "$SHELL_BIN" \
      >"$RUN_DIR/compositor.log" 2>&1 &
    echo $! >"$RUN_DIR/compositor.pid"

    for _ in $(seq 1 60); do
      [[ -S "${XDG_RUNTIME_DIR:-/run/user/$uid}/$SOCKET_NAME" ]] && break
      kill -0 "$(cat "$RUN_DIR/compositor.pid")" 2>/dev/null || {
        say "compositor died during startup — see $RUN_DIR/compositor.log"
        exit 2
      }
      sleep 0.5
    done
    [[ -S "${XDG_RUNTIME_DIR:-/run/user/$uid}/$SOCKET_NAME" ]] ||
      { say "no $SOCKET_NAME socket after 30 s — see compositor.log"; exit 2; }
    say "started: compositor pid $(cat "$RUN_DIR/compositor.pid") on $SOCKET_NAME in session $SEAT ($TTY); greeter session $GREETER will be restored on stop"
    ;;

  stop)
    # The flag goes up before anything is killed: the wiggler checks it between
    # wiggles and exits on its own, instead of dying mid-wiggle.
    : >"$RUN_DIR/stop-wiggle"
    for f in compositor wiggler uinput; do
      if [[ -f "$RUN_DIR/$f.pid" ]]; then
        kill "$(cat "$RUN_DIR/$f.pid")" 2>/dev/null || true
      fi
    done
    for _ in $(seq 1 20); do
      grep -l lumen-composito /proc/[0-9]*/comm >/dev/null 2>&1 || break
      sleep 0.5
    done
    if grep -l lumen-composito /proc/[0-9]*/comm >/dev/null 2>&1; then
      say "compositor still running after SIGTERM — NOT restored, escalate"
      exit 3
    fi
    GREETER=$(seat_session lumen-dm)
    if [[ -n "$GREETER" ]]; then
      sudo -n loginctl activate "$GREETER" || true
    else
      sudo -n systemctl restart lumen-dm.service || { say "greeter gone AND restart failed"; exit 3; }
    fi
    sleep 1
    ACTIVE=$(loginctl show-session "$(seat_session lumen-dm)" -p Active --value 2>/dev/null)
    bash "$ROOT/scripts/seat-session.sh" postcheck "$RUN_DIR" || true
    {
      echo "greeter session: $GREETER active=$ACTIVE"
      echo "drm master: $(sudo -n fuser -v /dev/dri/card1 2>&1 | grep -v '^ ' | tr -s ' ' || echo unknown)"
      echo "loadavg: $(cat /proc/loadavg)"
    } >"$RUN_DIR/restore.txt"
    [[ "$ACTIVE" == yes ]] || { say "greeter NOT active after restore — see $RUN_DIR/restore.txt"; exit 3; }
    say "stopped: compositor down, greeter session $GREETER active again"
    ;;

  *) usage 2 ;;
esac
