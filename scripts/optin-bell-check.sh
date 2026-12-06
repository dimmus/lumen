#!/usr/bin/env bash
# The opt-in seat probe for ADR-014 phase 3's bell (the panel's notification indicator and
# its history menu over io.lumen.Shell §5.2), in the brokered optin-check.sh shape: outside
# a broker lock the script re-execs itself under the tree's broker (class smoke, owner
# optin-bell-check.sh) and captures the whole brokered run — stdout (the verdict lines)
# into evidence/optin-bell-check.out, stderr (the broker's acquired line — its ticket — and
# any check errors) into evidence/optin-bell-broker.log, both tee'd so the console sees
# them as they happen and the ticket lands on disk.
#
#   scripts/optin-bell-check.sh <worktree> [evidence-dir]
#
# The session: lumen-shell --no-panel (the opt-in; the notification server stays its, §5.2)
# beside lumen-panel on the seat. The checks, one per acceptance row:
#   bell badge/state — the shell owns org.freedesktop.Notifications (GetState owned=true),
#     notify-send with an action lands in the history: GetState unread moves, the panel's
#     link refetches on the Changed ("bell state: … rows=1" in its log) and the strip
#     draws the indicator with its count ("layout bell … unread=1").
#   history menu opens — a click on the bell's cell opens it ("history menu: 1 rows").
#   Invoke round-trip — keyboard into the grabbing menu (Down ×3 → the history row, Right
#     → its Open/Remove submenu with Open selected, Enter → activate): the panel mints the
#     activation token (§3.4), Invokes, and the waiting notify-send prints the activated
#     action — ActionInvoked reached its sender, ActivationToken before it on the shell.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SELF="$(readlink -f "$0")"
WT="${1:?usage: optin-bell-check.sh <worktree> [evidence-dir]}"
EV="${2:-$WT/evidence/$(date +%F)-optin-bell-check}"
cd "$WT" || exit 2

if [[ -z "${LUMEN_SEAT_LOCKED:-}" && "${1:-}" != "-h" ]]; then
  # The capture starts before the broker does: its acquired line goes to stderr inside
  # cmd_acquire and cmd_with swallows stdout on success, so only this outer redirect
  # makes it land on disk (scripts/optin-check.sh's precedent).
  mkdir -p "$EV"
  "$ROOT/scripts/seat-lock.sh" with smoke optin-bell-check.sh -- \
    env LUMEN_SEAT_LOCKED=1 bash "$SELF" "$@" \
    > >(tee "$EV/optin-bell-check.out") \
    2> >(tee "$EV/optin-bell-broker.log" >&2)
  rc=$?
  for ((i = 0; i < 100; ++i)); do
    pgrep -P $$ >/dev/null 2>&1 || break
    sleep 0.05
  done
  exit "$rc"
fi

BUILD="$WT/build/test"
SOCKET=lumen-optin-bell
XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"

fail() { echo "OPTIN-BELL FAIL: $*" >&2; echo "OPTIN-BELL FAIL: $*"; exit 1; }
ok() { echo "OPTIN-BELL PASS: $*"; }
# A bounded wait for a file to grow the grep hit; echoes the last match.
await() { # <timeout-in-0.2s> <file> <pattern>
    local i out=""
    for ((i = 0; i < $1; ++i)); do
        out=$(grep -E "$3" "$2" 2>/dev/null | tail -1)
        [[ -n "$out" ]] && { echo "$out"; return 0; }
        sleep 0.2
    done
    return 1
}

echo "optin-bell: seat ticket ${LUMEN_SEAT_TICKET:-none} class ${LUMEN_SEAT_CLASS:-none}"

[[ -x "$BUILD/lumen-compositor" && -x "$BUILD/lumen-shell" && -x "$BUILD/lumen-panel" ]] ||
    fail "no binaries at $BUILD (build the tree first)"
command -v notify-send >/dev/null || fail "no notify-send"

# The injection nodes (the smokes' rule: by name — the virtual mouse, the internal
# keyboard — unless LUMEN_INJECT_* says otherwise), and the one injector shape.
# shellcheck source=inject-devices.sh
source "$ROOT/scripts/inject-devices.sh"
inject_pick_devices
for dev in "$POINTER_DEV" "$KEYBOARD_DEV"; do
    [[ -c "$dev" ]] || fail "$dev is not an input device node (start the tree's uinput holder)"
done
# Positions are LAYOUT (logical) coordinates — the panel's layout lines are logical —
# read from the compositor's `output … logical=WxH+X+Y` line.
inject() {
    sudo -n python3 -I "$ROOT/scripts/inject-input.py" --pointer "$POINTER_DEV" \
        --keyboard "$KEYBOARD_DEV" ${RELATIVE_DEV:+--relative "$RELATIVE_DEV"} \
        --layout "$COMP_LOG" "$@"
}

# The active seat0 session owned by this user (the smokes' rule).
sid=$(loginctl show-seat seat0 -p ActiveSession --value 2>/dev/null || true)
[[ -n "$sid" ]] || fail "no active seat0 session"
[[ "$(loginctl show-session "$sid" -p User --value 2>/dev/null)" == "$(id -u)" ]] ||
    fail "active seat0 session is not ours"
scope=$(loginctl show-session "$sid" -p Scope --value 2>/dev/null || true)
[[ -n "$scope" ]] || fail "active session has no scope"
SEAT_SCOPE="/sys/fs/cgroup/user.slice/user-$(id -u).slice/$scope"
[[ -e "$SEAT_SCOPE/cgroup.procs" ]] || fail "no cgroup.procs at $SEAT_SCOPE"

COMP_LOG="$EV/bell-comp.log"
SHELL_LOG="$EV/bell-shell.log"
PANEL_LOG="$EV/bell-panel.log"
NOTIFY_OUT="$EV/bell-notify.out"
rm -f "$COMP_LOG" "$SHELL_LOG" "$PANEL_LOG" "$NOTIFY_OUT" \
      "$XDG_RUNTIME_DIR/$SOCKET" "$XDG_RUNTIME_DIR/$SOCKET.lock"

cleanup() {
    [[ -n "${PANEL_PID:-}" ]] && kill "$PANEL_PID" 2>/dev/null
    [[ -n "${SH_PID:-}" ]] && kill "$SH_PID" 2>/dev/null
    sleep 1
    [[ -n "${COMP_PID:-}" ]] && kill "$COMP_PID" 2>/dev/null
    sleep 2
    kill -9 "$PANEL_PID" "$SH_PID" "$COMP_PID" 2>/dev/null
    return 0
}
trap cleanup EXIT

# The compositor on the seat, in the session's cgroup; the shell --no-panel beside it;
# the panel as the opt-in strip's process.
sudo -n tee "$SEAT_SCOPE/cgroup.procs" >/dev/null <<< "$$" || fail "cannot join the seat session"
env LUMEN_LOG=debug "$BUILD/lumen-compositor" "$SOCKET" >"$COMP_LOG" 2>&1 &
COMP_PID=$!
COMP_READY=0
for ((i = 0; i < 100; ++i)); do
    [[ -e "$XDG_RUNTIME_DIR/$SOCKET" ]] && { COMP_READY=1; break; }
    sleep 0.2
done
(( COMP_READY )) || fail "compositor socket never appeared"
env LUMEN_LOG=debug "$BUILD/lumen-shell" --no-panel --display "$SOCKET" >"$SHELL_LOG" 2>&1 &
SH_PID=$!
env LUMEN_LOG=debug "$BUILD/lumen-panel" --display "$SOCKET" >"$PANEL_LOG" 2>&1 &
PANEL_PID=$!

# ── the session came up ──
BUSNAME=$(await 150 "$SHELL_LOG" 'io.lumen.Shell at /io/lumen/Shell on :1\.[0-9]*' |
          awk '{print $NF}') || { tail -5 "$SHELL_LOG"; fail "io.lumen.Shell never came up"; }
ok "interface up: io.lumen.Shell at /io/lumen/Shell on $BUSNAME (the shell --no-panel)"
grep -q 'namespace=lumen-background' "$COMP_LOG" || fail "the background never drew"
grep -q 'panel drawn' "$PANEL_LOG" || { tail -5 "$PANEL_LOG"; fail "the strip never drew"; }
ok "the panel's strip drew (opt-in beside the --no-panel shell)"

# The bell's link discovered the shell on the bus.
LINK=$(await 100 "$PANEL_LOG" 'launcher link open on :1\.[0-9]*') ||
    fail "the panel's shell link never opened"
ok "the shell link opened ($LINK)"


# ── row 1: the bell's switch (SetDnd on the link) and the badge ──
state() { busctl --user call "$BUSNAME" /io/lumen/Shell io.lumen.Shell GetState 2>&1; }

# Idempotency: the shell persists dnd and history across runs (its state file), so a run
# after a failed one inherits the leftovers and fails on assumptions, never on the
# product (the 22:24 recorded run left dnd=true and did exactly that). Normalize to a
# known start through the interface under test itself.
ST=$(state)
if [[ "$ST" == *" true true "* ]]; then
    busctl --user call "$BUSNAME" /io/lumen/Shell io.lumen.Shell SetDnd b false >/dev/null ||
        fail "cannot reset the persisted dnd"
    for ((i = 0; i < 50; ++i)); do
        ST=$(state); [[ "$ST" == *" true false "* ]] && break; sleep 0.2
    done
    [[ "$ST" == *" true false "* ]] || { echo "$ST"; fail "dnd did not reset"; }
fi
if [[ "$ST" != *" true false 0 "* ]]; then
    busctl --user call "$BUSNAME" /io/lumen/Shell io.lumen.Shell ClearHistory >/dev/null 2>&1 || true
    for ((i = 0; i < 50; ++i)); do
        ST=$(state); [[ "$ST" == *" true false 0 "* ]] && break; sleep 0.2
    done
    [[ "$ST" == *" true false 0 "* ]] || { echo "$ST"; fail "history did not clear"; }
fi
await 100 "$PANEL_LOG" 'bell state: owned=1 dnd=0 unread=0' >/dev/null ||
    { tail -5 "$PANEL_LOG"; fail "the panel never refetched the normalized state"; }
ok "normalized start: owned, dnd=false, unread=0 ($ST)"
ST=$(state)
[[ "$ST" == *" true "* ]] || { echo "$ST"; fail "GetState not owned at start: $ST"; }
ok "GetState at start: the shell owns org.freedesktop.Notifications, history empty"
BELL=$(await 100 "$PANEL_LOG" 'layout bell x=[0-9]+ w=[0-9]+ unread=0') ||
    { tail -5 "$PANEL_LOG"; fail "the strip never laid the bell out"; }
ok "the strip draws the indicator ($BELL)"

# A middle click on the bell — KDE's do-not-disturb gesture (ADR-011 N4) — runs the
# link's SetDnd; the shell persists it and answers with a Changed. DND matters for the
# badge too: a dnd arrival goes straight into the history, open and unread (N4), so the
# probe's row is at once counted and invokable — can_invoke needs the entry open.
BX=$(sed -E 's/.*layout bell x=([0-9]+) w=.*/\1/' <<< "$BELL")
BW=$(sed -E 's/.*layout bell x=[0-9]+ w=([0-9]+).*/\1/' <<< "$BELL")
(( BX > 0 && BW > 0 )) || fail "unreadable bell geometry: $BELL"
# The click needs compositor-side pointer focus on the panel's layer surface first —
# twice this seat moved the cursor without focusing the layer (the click then landed on
# nothing and the row read as a product failure). Proof or re-issue; fail loudly.
focused=0
for attempt in 1 2 3; do
    inject move $((BX + BW / 2)) 16 || fail "cannot move the pointer to the bell"
    for ((i = 0; i < 50; ++i)); do
        grep -q 'focus pointer layer' "$COMP_LOG" 2>/dev/null && { focused=1; break; }
        sleep 0.2
    done
    [[ "$focused" == 1 ]] && break
done
[[ "$focused" == 1 ]] || { tail -8 "$COMP_LOG"; fail "the compositor never focused the panel's layer (seat variance)"; }
ok "pointer focus proof: the compositor focused the panel's layer"
inject button middle click || fail "cannot middle-click"
for ((i = 0; i < 50; ++i)); do
    ST=$(state)
    [[ "$ST" == *" true true "* ]] && break
    sleep 0.2
done
[[ "$ST" == *" true true "* ]] || { echo "$ST"; tail -5 "$SHELL_LOG"; fail "SetDnd did not move the state: $ST"; }
ok "the bell's middle click set do-not-disturb (GetState dnd=true, the shell persists it)"
await 100 "$PANEL_LOG" 'bell state: owned=1 dnd=1 unread=0 rows=0' >/dev/null ||
    { tail -5 "$PANEL_LOG"; fail "the panel never refetched the dnd state"; }
ok "the panel refetched on the Changed: bell state owned=1 dnd=1"

# notify-send with an action, waiting on it: the sender stays on the bus, so the
# history row is invokable (has_actions), and its stdout names the action activated.
# Under dnd it lands straight in the history, open and unread.
env NOTIFY_SEND="$(command -v notify-send)" bash -c '
    "$NOTIFY_SEND" --app-name="Bell Probe" --action="default=Open" \
        --expire-time=0 "Probe summary" "Probe body" > "'"$NOTIFY_OUT"'" 2>&1
' &
NOTIFY_PID=$!
for ((i = 0; i < 50; ++i)); do
    ST=$(state)
    [[ "$ST" == *" true true 1 "* ]] && break
    sleep 0.2
done
[[ "$ST" == *" true true 1 "* ]] ||
    { echo "$ST"; tail -5 "$SHELL_LOG"; fail "GetState unread did not move: $ST"; }
ok "notify-send landed: GetState unread=1 (dnd on: open in the history, actions invokable)"
await 100 "$PANEL_LOG" 'bell state: owned=1 dnd=1 unread=1 rows=1' >/dev/null ||
    { tail -5 "$PANEL_LOG"; fail "the panel never refetched the bell state"; }
ok "the panel refetched the bell: owned=1 dnd=1 unread=1 rows=1"
BELL=$(await 100 "$PANEL_LOG" 'layout bell x=[0-9]+ w=[0-9]+ unread=1') ||
    { tail -5 "$PANEL_LOG"; fail "the strip never redrew the count"; }
ok "the strip draws the badge: unread=1 ($BELL)"

# ── row 2: the history menu opens (the geometry from the badge's line) ──
BX=$(sed -E 's/.*layout bell x=([0-9]+) w=.*/\1/' <<< "$BELL")
BW=$(sed -E 's/.*layout bell x=[0-9]+ w=([0-9]+).*/\1/' <<< "$BELL")
(( BX > 0 && BW > 0 )) || fail "unreadable bell geometry: $BELL"
inject move $((BX + BW / 2)) 16 || fail "cannot move the pointer to the bell"
inject button left click || fail "cannot click"
await 100 "$PANEL_LOG" 'history menu: 1 rows' >/dev/null ||
    { tail -8 "$PANEL_LOG"; fail "the history menu never opened"; }
ok "a click on the bell opens the history menu (keyboard flips to on_demand)"

# ── row 3: the Invoke round-trip reaches ActionInvoked ──
# Down ×3: Do not disturb → Clear all → the probe's history row; Right opens its
# submenu (Open pre-selected); Enter activates it — the panel mints the token, Invokes,
# and the shell answers ActivationToken then ActionInvoked.
keytap() {
    inject key "$1" tap || fail "cannot inject key $1"
}
keytap KEY_DOWN; sleep 0.3
keytap KEY_DOWN; sleep 0.3
keytap KEY_DOWN; sleep 0.3
keytap KEY_RIGHT; sleep 0.6
keytap KEY_ENTER
# The waiting notify-send prints the activated action's key.
NOTIFY_HIT=0
for ((i = 0; i < 100; ++i)); do
    grep -q 'default' "$NOTIFY_OUT" 2>/dev/null && { NOTIFY_HIT=1; break; }
    sleep 0.2
done
[[ "$NOTIFY_HIT" == 1 ]] || { echo "--- notify:"; cat "$NOTIFY_OUT" 2>/dev/null
    tail -12 "$PANEL_LOG"; tail -6 "$SHELL_LOG"; fail "ActionInvoked never reached the sender"; }
ok "the invoke round-trip: notify-send's action activated ($(cat "$NOTIFY_OUT"))"
# The header's claim, checked on the shell's own log: the token left before the action's
# Invoke named it (§3.4's order — test_shell_dbus pins the server side; this is the live
# wire's word).
TOK=$(await 100 "$SHELL_LOG" 'shell\.dbus: io\.lumen\.Shell: ActivationToken [0-9]+ token=yes') ||
    { tail -6 "$SHELL_LOG"; fail "the shell never minted the invoke's ActivationToken"; }
INV=$(await 100 "$SHELL_LOG" 'shell\.dbus: io\.lumen\.Shell: Invoke [0-9]+ key="default" token=yes') ||
    { tail -6 "$SHELL_LOG"; fail "the shell never received the history Invoke"; }
[[ "$(grep -n 'Shell: ActivationToken [0-9][0-9]* token=yes' "$SHELL_LOG" | head -1 | cut -d: -f1)" -lt \
    "$(grep -n 'Shell: Invoke [0-9][0-9]* key="default" token=yes' "$SHELL_LOG" | tail -1 | cut -d: -f1)" ]] ||
    { grep -n 'ActivationToken\|Shell: Invoke' "$SHELL_LOG" | tail -6
      fail "the shell's Invoke preceded its ActivationToken"; }
ok "the shell's order: ActivationToken before the Invoke ($TOK, then $INV)"
grep -q 'history: closed\|menu history: closed' "$PANEL_LOG" 2>/dev/null || true

echo "OPTIN-BELL VERDICT: PASS"
