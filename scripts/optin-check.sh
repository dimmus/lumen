#!/usr/bin/env bash
# ADR-014 phase 4: the in-shell strip is gone — this checks the shell-only shape
# (no flag; the shell itself no longer draws a strip, and this script starts no
# lumen-panel — the default session shape's strip is the session's own spawn,
# exercised by the app-smoke). The checks: io.lumen.Shell
# §5.3 on the shell's user bus. Formerly the phase-2 opt-in (--no-panel), committed from
# run 2's ad-hoc procedure — the t5 session's
# evidence copy of this file (evidence/2026-11-30-t5-shell-no-panel/optin-check.sh there)
# plus the provenance its ad-hoc run lacked: run under the seat broker with both capture
# streams tee'd into the evidence dir, so a fresh run leaves the broker's
# `seat-lock: acquired … ticket=` line on disk. The t5 optin's tickets were session-observed
# only (the evidence copy's stdout went unredirected; cmd_with re-echoes the ticket on
# failure only, scripts/seat-lock.sh:319) — the gap this script closes.
#
#   scripts/optin-check.sh <worktree> [evidence-dir]
#
# One argument: the worktree holding the build (lumen-compositor and lumen-shell side by
# side in build/test). The evidence dir defaults to <worktree>/evidence/<date>-optin-check
# (gitignored, like every smoke's). Outside a broker lock the script re-execs itself under
# the tree's broker (class smoke, owner optin-check.sh) and captures the whole brokered run:
# stdout (the check's verdict lines) into evidence/optin-check.out, stderr (the broker's
# acquired line — its release is silent on success, scripts/seat-lock.sh:337 — and any
# check errors) into evidence/optin-broker.log — tee'd, so the console still sees both as
# they happen. The checks themselves: the shell runs
# on the seat; the compositor log carries no strip namespace (lumen-panel — nothing
# here starts the panel, so none can map one) while the
# background's (lumen-background) shows, the io.lumen.Shell interface comes up on the
# shell's user bus with the N1 ordering (after the first own surface drew), ToggleLauncher
# opens the launcher (the lumen-launcher namespace appears), the LauncherOpen readback
# follows, and PointerOutput round-trips set → get.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SELF="$(readlink -f "$0")"
WT="${1:?usage: optin-check.sh <worktree> [evidence-dir]}"
EV="${2:-$WT/evidence/$(date +%F)-optin-check}"
cd "$WT" || exit 2

if [[ -z "${LUMEN_SEAT_LOCKED:-}" && "${1:-}" != "-h" ]]; then
  # The capture starts before the broker does: its acquired line goes to stderr inside
  # cmd_acquire (scripts/seat-lock.sh:218) and cmd_with swallows stdout on success
  # (scripts/seat-lock.sh:319), so only this outer redirect makes it land on disk —
  # whatever the checks then do (fail fast, no binaries, a failing sub-check).
  mkdir -p "$EV"
  "$ROOT/scripts/seat-lock.sh" with smoke optin-check.sh -- \
    env LUMEN_SEAT_LOCKED=1 bash "$SELF" "$@" \
    > >(tee "$EV/optin-check.out") \
    2> >(tee "$EV/optin-broker.log" >&2)
  rc=$?
  # bash waits for neither tee at exit (and $! is no help: on this bash a plain
  # command's redirection substitutions leave it empty), so wait for them the
  # reliable way — once the brokered run is reaped they are this shell's only
  # remaining children, and gone means exited means both evidence files are
  # final. Bounded at 5 s: a leaked descriptor holding a tee's stdin open must
  # not hang the caller that reads the evidence dir next.
  for ((i = 0; i < 100; ++i)); do
    pgrep -P $$ >/dev/null 2>&1 || break
    sleep 0.05
  done
  exit "$rc"
fi

BUILD="$WT/build/test"
SOCKET=lumen-t5optin
XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"

fail() { echo "OPTIN FAIL: $*" >&2; echo "OPTIN FAIL: $*"; exit 1; }
ok() { echo "OPTIN PASS: $*"; }

# The seat provenance, tied into the captured stdout before anything else runs — the
# broker's acquired line lives in optin-broker.log; this is the verdicts' own pointer to
# the same ticket, emitted even where the checks stop (no binaries, no seat session).
echo "optin: seat ticket ${LUMEN_SEAT_TICKET:-none} class ${LUMEN_SEAT_CLASS:-none}"

# Fail before anything seat-touching when the build is missing (the harness fixture's
# staged, seatless invocation stops exactly here).
[[ -x "$BUILD/lumen-compositor" && -x "$BUILD/lumen-shell" ]] ||
    fail "no binaries at $BUILD (build the tree first)"

# The active seat0 session owned by this user (the smokes' rule).
sid=$(loginctl show-seat seat0 -p ActiveSession --value 2>/dev/null || true)
[[ -n "$sid" ]] || fail "no active seat0 session"
[[ "$(loginctl show-session "$sid" -p User --value 2>/dev/null)" == "$(id -u)" ]] ||
    fail "active seat0 session is not ours"
scope=$(loginctl show-session "$sid" -p Scope --value 2>/dev/null || true)
[[ -n "$scope" ]] || fail "active session has no scope"
SEAT_SCOPE="/sys/fs/cgroup/user.slice/user-$(id -u).slice/$scope"
[[ -e "$SEAT_SCOPE/cgroup.procs" ]] || fail "no cgroup.procs at $SEAT_SCOPE"

COMP_LOG="$EV/optin-comp.log"
SHELL_LOG="$EV/optin-shell.log"
rm -f "$COMP_LOG" "$SHELL_LOG" "$XDG_RUNTIME_DIR/$SOCKET" "$XDG_RUNTIME_DIR/$SOCKET.lock"

# The compositor on the seat, in the session's cgroup, debugging logged.
sudo -n tee "$SEAT_SCOPE/cgroup.procs" >/dev/null <<< "$$" || fail "cannot join the seat session"
env LUMEN_LOG=debug "$BUILD/lumen-compositor" "$SOCKET" --shell "$BUILD/lumen-shell" \
    >"$COMP_LOG" 2>&1 &
COMP=$!

# The shell connected to it, also debugging logged.
COMP_READY=0
for ((i = 0; i < 100; ++i)); do
    [[ -e "$XDG_RUNTIME_DIR/$SOCKET" ]] && { COMP_READY=1; break; }
    sleep 0.2
done
(( COMP_READY )) || { kill "$COMP" 2>/dev/null; fail "compositor socket never appeared"; }
env LUMEN_LOG=debug "$BUILD/lumen-shell" --display "$SOCKET" \
    >"$SHELL_LOG" 2>&1 &
SH=$!

# N1 as amended: the bus (and the interface on it) opens once the first own
# surface — here the background — has drawn. Wait for the interface line.
BUSNAME=""
for ((i = 0; i < 150; ++i)); do
    BUSNAME=$(grep -o 'io.lumen.Shell at /io/lumen/Shell on :1\.[0-9]*' "$SHELL_LOG" 2>/dev/null |
              awk '{print $NF}')
    [[ -n "$BUSNAME" ]] && break
    sleep 0.2
done
[[ -n "$BUSNAME" ]] || { kill "$SH" "$COMP" 2>/dev/null; fail "io.lumen.Shell never came up"; }
ok "interface up: io.lumen.Shell at /io/lumen/Shell on $BUSNAME (after the background drew)"
grep -q 'namespace=lumen-background' "$COMP_LOG" || {
    kill "$SH" "$COMP" 2>/dev/null; fail "the background never drew"; }

# 1. No strip namespace in the compositor log: the shell maps none of its own, and
#    this script starts no panel — the default shape's lumen-panel is the session's
#    spawn (the app-smoke drives it), so a run here cannot exercise that process.
PANELS=$(grep -c 'namespace=lumen-panel' "$COMP_LOG" || true)
[[ "$PANELS" == 0 ]] || { kill "$SH" "$COMP" 2>/dev/null; fail "strip namespace appeared ($PANELS)"; }
ok "no namespace=lumen-panel in the compositor log (no panel started here)"

# 2. ToggleLauncher: the launcher's layer surface appears.
busctl --user call "$BUSNAME" /io/lumen/Shell io.lumen.Shell ToggleLauncher >/dev/null ||
    { kill "$SH" "$COMP" 2>/dev/null; fail "ToggleLauncher failed"; }
LAUNCHER=0
for ((i = 0; i < 100; ++i)); do
    LAUNCHER=$(grep -c 'namespace=lumen-launcher' "$COMP_LOG" || true)
    [[ "$LAUNCHER" -ge 1 ]] && break
    sleep 0.2
done
[[ "$LAUNCHER" -ge 1 ]] || { kill "$SH" "$COMP" 2>/dev/null; fail "the launcher never drew"; }
ok "launcher drew via ToggleLauncher (namespace=lumen-launcher in the compositor log)"

# 3. The LauncherOpen readback is true while it is open.
OPEN=$(busctl --user call "$BUSNAME" /io/lumen/Shell org.freedesktop.DBus.Properties Get \
       ss io.lumen.Shell LauncherOpen 2>&1)
[[ "$OPEN" == *"b true"* ]] || { kill "$SH" "$COMP" 2>/dev/null; fail "LauncherOpen=$OPEN"; }
ok "LauncherOpen reads true while the launcher is open"

# 4. Toggling again closes it.
busctl --user call "$BUSNAME" /io/lumen/Shell io.lumen.Shell ToggleLauncher >/dev/null ||
    { kill "$SH" "$COMP" 2>/dev/null; fail "second ToggleLauncher failed"; }
sleep 1
CLOSED=$(busctl --user call "$BUSNAME" /io/lumen/Shell org.freedesktop.DBus.Properties Get \
         ss io.lumen.Shell LauncherOpen 2>&1)
[[ "$CLOSED" == *"b false"* ]] || { kill "$SH" "$COMP" 2>/dev/null; fail "LauncherOpen=$CLOSED"; }
ok "second ToggleLauncher closes it (LauncherOpen false)"

# 5. PointerOutput set → get.
busctl --user call "$BUSNAME" /io/lumen/Shell io.lumen.Shell SetPointerOutput s eDP-1 >/dev/null ||
    { kill "$SH" "$COMP" 2>/dev/null; fail "SetPointerOutput failed"; }
PO=$(busctl --user call "$BUSNAME" /io/lumen/Shell org.freedesktop.DBus.Properties Get \
     ss io.lumen.Shell PointerOutput 2>&1)
[[ "$PO" == *"eDP-1"* ]] || { kill "$SH" "$COMP" 2>/dev/null; fail "PointerOutput=$PO"; }
ok "PointerOutput set/get round-trips (eDP-1)"

kill "$SH" 2>/dev/null; sleep 1
kill "$COMP" 2>/dev/null; sleep 2
kill -9 "$SH" "$COMP" 2>/dev/null
echo "OPTIN VERDICT: PASS"
