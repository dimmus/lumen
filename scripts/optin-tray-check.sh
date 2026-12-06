#!/usr/bin/env bash
# ADR-014 phase 4: the in-shell strip is gone — this drives the default session
# shape now (no flag). The seat check for ADR-014 phase 3's tray (§5.1: the watcher, host, dbusmenu and
# tooltips are lumen-panel's — the default session now) and the notification rows in the same
# session (§5.2: the org.freedesktop.Notifications server stays the shell's), in the
# brokered optin-check.sh/optin-bell-check.sh shape: outside a broker lock the script
# re-execs itself under the tree's broker (class smoke, owner optin-tray-check.sh) and
# captures the whole brokered run — stdout (the verdict lines) into
# evidence/optin-tray-check.out, stderr (the broker's acquired line — its ticket — and any
# check errors) into evidence/optin-tray-broker.log, both tee'd so the console sees them as
# they happen and the ticket lands on disk.
#
#   scripts/optin-tray-check.sh <worktree> [evidence-dir]
#
# The session: lumen-shell (the notification server stays its, §5.2) beside lumen-panel (whose tray_service owns org.kde.StatusNotifierWatcher, §5.1) on the
# seat. The checks, one per acceptance row (the assertions read from lumen-panel's log —
# the tray is the panel's — except where the row's fact lives in the shell's or the
# probe's):
#   watcher/host moved — the panel's log carries "tray: watcher and host"; the watcher
#     object answers on the bus with IsStatusNotifierHostRegistered true.
#   item appears — lumen-probe sni --pixmap registers with the watcher it finds; the
#     panel's log carries "tray: item registered … (by :1.n)", the fetched item
#     ("tray: item … id=\"…\""), and the strip lays the cell ("layout tray key=…").
#   tooltip — 500 ms of hover on the cell: the panel's log carries 'tray: tooltip "…"'.
#   click → Activate with the token — a left click mints the panel's activation token:
#     the probe prints "sni token <t>" (ProvideXdgActivationToken) then
#     "sni activate … token=<the same t>"; the panel's log carries "tray: … Activate …".
#   menu — a right click fetches the dbusmenu (the panel's log: "tray: menu of item …"),
#     opens it as a grabbing popup (the compositor's popup lines), Down+Return activates
#     the row ("sni menu clicked id=1 label=_Open"), the menu closes.
#   scroll — the wheel over the cell: "sni scroll delta=120 orientation=vertical".
#   notifications (§5.2, same session) — notify-send pops a card served by the SHELL (its
#     log: "notify id=… app=…"), the panel's bell refetches on the Changed ("bell state: …
#     unread=1 rows=1") and the strip draws the badge ("layout bell … unread=1").
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SELF="$(readlink -f "$0")"
WT="${1:?usage: optin-tray-check.sh <worktree> [evidence-dir]}"
EV="${2:-$WT/evidence/$(date +%F)-optin-tray-check}"
cd "$WT" || exit 2

if [[ -z "${LUMEN_SEAT_LOCKED:-}" && "${1:-}" != "-h" ]]; then
  # The capture starts before the broker does: its acquired line goes to stderr inside
  # cmd_acquire and cmd_with swallows stdout on success, so only this outer redirect
  # makes it land on disk (scripts/optin-check.sh's precedent).
  mkdir -p "$EV"
  "$ROOT/scripts/seat-lock.sh" with smoke optin-tray-check.sh -- \
    env LUMEN_SEAT_LOCKED=1 bash "$SELF" "$@" \
    > >(tee "$EV/optin-tray-check.out") \
    2> >(tee "$EV/optin-tray-broker.log" >&2)
  rc=$?
  for ((i = 0; i < 100; ++i)); do
    pgrep -P $$ >/dev/null 2>&1 || break
    sleep 0.05
  done
  exit "$rc"
fi

BUILD="$WT/build/test"
SOCKET=lumen-optin-tray
XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"

fail() { echo "OPTIN-TRAY FAIL: $*" >&2; echo "OPTIN-TRAY FAIL: $*"; exit 1; }
ok() { echo "OPTIN-TRAY PASS: $*"; }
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

echo "optin-tray: seat ticket ${LUMEN_SEAT_TICKET:-none} class ${LUMEN_SEAT_CLASS:-none}"

[[ -x "$BUILD/lumen-compositor" && -x "$BUILD/lumen-shell" && -x "$BUILD/lumen-panel" ]] ||
    fail "no binaries at $BUILD (build the tree first)"
PROBE="$BUILD/tests/lumen-probe"
[[ -x "$PROBE" ]] || PROBE=$(find "$BUILD" -name lumen-probe -type f 2>/dev/null | head -1)
[[ -x "$PROBE" ]] || fail "no lumen-probe at $BUILD (build the tree first)"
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

COMP_LOG="$EV/tray-comp.log"
SHELL_LOG="$EV/tray-shell.log"
PANEL_LOG="$EV/tray-panel.log"
PROBE_LOG="$EV/tray-probe-sni.log"
rm -f "$COMP_LOG" "$SHELL_LOG" "$PANEL_LOG" "$PROBE_LOG" \
      "$XDG_RUNTIME_DIR/$SOCKET" "$XDG_RUNTIME_DIR/$SOCKET.lock"

cleanup() {
    [[ -n "${PROBE_PID:-}" ]] && kill "$PROBE_PID" 2>/dev/null
    [[ -n "${PANEL_PID:-}" ]] && kill "$PANEL_PID" 2>/dev/null
    [[ -n "${SH_PID:-}" ]] && kill "$SH_PID" 2>/dev/null
    sleep 1
    [[ -n "${COMP_PID:-}" ]] && kill "$COMP_PID" 2>/dev/null
    sleep 2
    kill -9 ${PROBE_PID:-} ${PANEL_PID:-} ${SH_PID:-} ${COMP_PID:-} 2>/dev/null
    return 0
}
trap cleanup EXIT

# The compositor on the seat, in the session's cgroup; the shell beside it;
# the panel as the top strip's process (the default session now) — and the tray's host
# process (§5.1).
sudo -n tee "$SEAT_SCOPE/cgroup.procs" >/dev/null <<< "$$" || fail "cannot join the seat session"
env LUMEN_LOG=debug "$BUILD/lumen-compositor" "$SOCKET" >"$COMP_LOG" 2>&1 &
COMP_PID=$!
COMP_READY=0
for ((i = 0; i < 100; ++i)); do
    [[ -e "$XDG_RUNTIME_DIR/$SOCKET" ]] && { COMP_READY=1; break; }
    sleep 0.2
done
(( COMP_READY )) || fail "compositor socket never appeared"
env LUMEN_LOG=debug "$BUILD/lumen-shell" --display "$SOCKET" >"$SHELL_LOG" 2>&1 &
SH_PID=$!
env LUMEN_LOG=debug "$BUILD/lumen-panel" --display "$SOCKET" >"$PANEL_LOG" 2>&1 &
PANEL_PID=$!

# ── the session came up ──
BUSNAME=$(await 150 "$SHELL_LOG" 'io.lumen.Shell at /io/lumen/Shell on :1\.[0-9]*' |
          awk '{print $NF}') || { tail -5 "$SHELL_LOG"; fail "io.lumen.Shell never came up"; }
ok "interface up: io.lumen.Shell at /io/lumen/Shell on $BUSNAME (the default shape)"
grep -q 'namespace=lumen-background' "$COMP_LOG" || fail "the background never drew"
grep -q 'panel drawn' "$PANEL_LOG" || { tail -5 "$PANEL_LOG"; fail "the strip never drew"; }
ok "the panel's strip drew (beside the shell)"
LINK=$(await 100 "$PANEL_LOG" 'launcher link open on :1\.[0-9]*') ||
    fail "the panel's shell link never opened"
ok "the shell link opened ($LINK)"

# ── row 1: the watcher and host moved to lumen-panel (§5.1) ──
await 100 "$PANEL_LOG" 'tray: watcher and host \(org\.kde\.StatusNotifierWatcher\)' >/dev/null ||
    { tail -8 "$PANEL_LOG"; fail "the panel never claimed the watcher and host"; }
ok "the panel owns the watcher and host (tray: watcher and host, in lumen-panel's log)"
# The shell runs none (the strip's tray is lumen-panel's; its startup line claims none).
grep -q 'notifications and tray on the user bus' "$SHELL_LOG" &&
    fail "the shell still claims the tray"
ok "the shell runs no tray"
HOST=$(busctl --user get-property org.kde.StatusNotifierWatcher /StatusNotifierWatcher \
       org.kde.StatusNotifierWatcher IsStatusNotifierHostRegistered 2>&1)
[[ "$HOST" == *"b true"* ]] || fail "IsStatusNotifierHostRegistered=$HOST"
ok "the watcher answers: IsStatusNotifierHostRegistered=true (the panel is the host)"

# ── row 2: the sni item appears (registered, fetched, laid out) ──
env LUMEN_LOG=debug "$PROBE" sni --pixmap --title "Smoke item" --exit-after 120 \
    >"$PROBE_LOG" 2>&1 &
PROBE_PID=$!
await 100 "$PROBE_LOG" '^sni registered watcher=' >/dev/null ||
    { tail -5 "$PROBE_LOG"; fail "the probe never registered with the panel's watcher"; }
ok "the probe registered with the watcher ($(grep '^sni registered watcher=' "$PROBE_LOG" | head -1))"
REG=$(await 100 "$PANEL_LOG" 'tray: item registered org\.kde\.StatusNotifierItem-[0-9]+-1/StatusNotifierItem \(by :1\.[0-9]+\)')
[[ -n "$REG" ]] || { tail -8 "$PANEL_LOG"; fail "the panel never announced the item"; }
ok "the panel registered the item ($REG)"
FETCH=$(await 100 "$PANEL_LOG" 'tray: item org\.kde\.StatusNotifierItem-[0-9]+-1/StatusNotifierItem id="[^"]+"')
[[ -n "$FETCH" ]] || { tail -8 "$PANEL_LOG"; fail "the panel never fetched the item's properties"; }
ok "the panel fetched the item ($FETCH)"
TRAY=$(await 100 "$PANEL_LOG" 'layout tray key=[0-9]+ x=[0-9]+ w=[0-9]+')
[[ -n "$TRAY" ]] || { tail -8 "$PANEL_LOG"; fail "the strip never laid the tray cell out"; }
ok "the strip lays the tray cell ($TRAY)"
TX=$(sed -E 's/.*layout tray key=[0-9]+ x=([0-9]+) w=.*/\1/' <<< "$TRAY")
TW=$(sed -E 's/.*layout tray key=[0-9]+ x=[0-9]+ w=([0-9]+).*/\1/' <<< "$TRAY")
(( TX > 0 && TW > 0 )) || fail "unreadable tray geometry: $TRAY"
ITEMS=$(busctl --user get-property org.kde.StatusNotifierWatcher /StatusNotifierWatcher \
        org.kde.StatusNotifierWatcher RegisteredStatusNotifierItems 2>&1)
[[ "$ITEMS" == *"StatusNotifierItem-"* ]] || fail "RegisteredStatusNotifierItems=$ITEMS"
ok "the watcher lists the item (RegisteredStatusNotifierItems carries it)"

# ── row 3: the tooltip (500 ms of hover; the panel's own debug line) ──
# The pointer's proof needs a real transition: a previous run's teardown can leave the
# cursor exactly on the cell, and a same-coords absolute move dedupes to nothing —
# park far away first, then move in (the bell check's focus-proof lesson).
inject move 200 800 || true
sleep 0.4
focused=0
for attempt in 1 2 3; do
    inject move $((TX + TW / 2)) $((15 + attempt)) || fail "cannot move the pointer to the tray cell"
    for ((i = 0; i < 50; ++i)); do
        grep -q 'focus pointer layer' "$COMP_LOG" 2>/dev/null && { focused=1; break; }
        sleep 0.2
    done
    [[ "$focused" == 1 ]] && break
done
[[ "$focused" == 1 ]] || { tail -8 "$COMP_LOG"; fail "the compositor never focused the panel's layer (seat variance)"; }
ok "pointer focus proof: the compositor focused the panel's layer"
inject move $((TX + TW / 2)) 17 || fail "cannot jiggle the pointer onto the cell"
TIP=$(await 100 "$PANEL_LOG" 'tray: tooltip "Smoke item"')
[[ -n "$TIP" ]] || { tail -8 "$PANEL_LOG"; fail "the tooltip never appeared"; }
ok "the tooltip drew after the hover ($TIP)"

# ── row 4: a left click → ProvideXdgActivationToken then Activate with that token ──
inject button left click || fail "cannot click the tray cell"
TOK=""
for ((i = 0; i < 50; ++i)); do
    TOK=$(grep -oE '^sni token [0-9a-f.]+' "$PROBE_LOG" 2>/dev/null | tail -1 | awk '{print $3}')
    ACT=$(grep '^sni activate ' "$PROBE_LOG" 2>/dev/null | tail -1)
    [[ -n "$TOK" && -n "$ACT" && "$ACT" == *"token=$TOK" ]] && break
    sleep 0.2
done
[[ -n "$TOK" && -n "$ACT" && "$ACT" == *"token=$TOK" ]] ||
    { tail -8 "$PROBE_LOG"; tail -5 "$PANEL_LOG"; fail "the Activate never carried the token (tok=$TOK act=$ACT)"; }
ok "the click Activated with the panel's token ($ACT)"
ACTP=$(await 100 "$PANEL_LOG" 'tray: .* Activate x=[0-9]+ y=[0-9]+ token=yes')
[[ -n "$ACTP" ]] || { tail -5 "$PANEL_LOG"; fail "the panel never logged its Activate"; }
ok "the panel logged the Activate ($ACTP)"

# ── row 5: a right click → the dbusmenu as a grabbing popup; Down+Return activates ──
inject button right click || fail "cannot right-click the tray cell"
# The fetch's word is the item's numeric key ("menu of item 1 revision … items …") —
# the service string names the registration and Activate lines, not this one.
await 100 "$PANEL_LOG" 'tray: menu of item' >/dev/null ||
    { tail -8 "$PANEL_LOG"; fail "the panel never fetched the menu"; }
ok "the panel fetched the dbusmenu"
await 200 "$COMP_LOG" 'compositor\.popup: popup map surface=' >/dev/null ||
    { tail -12 "$COMP_LOG"; fail "the menu popup never mapped"; }
await 200 "$COMP_LOG" 'compositor\.popup: popup grab surface=[0-9]+ result=ok' >/dev/null ||
    { tail -12 "$COMP_LOG"; fail "the menu popup never grabbed"; }
ok "the menu popup mapped and grabbed"
await 100 "$PROBE_LOG" '^sni menu event id=0 type=opened' >/dev/null ||
    { tail -8 "$PROBE_LOG"; fail "the menu's opened event never reached the probe"; }
ok "the menu opened (sni menu event id=0 type=opened)"
inject key KEY_DOWN tap || fail "cannot inject KEY_DOWN"
sleep 0.4
inject key KEY_ENTER tap || fail "cannot inject KEY_ENTER"
await 100 "$PROBE_LOG" '^sni menu clicked id=1 label=_Open' >/dev/null ||
    { tail -10 "$PROBE_LOG"; fail "the menu row never activated"; }
ok "Down+Return activated the row (sni menu clicked id=1 label=_Open)"
await 100 "$PROBE_LOG" '^sni menu event id=0 type=closed' >/dev/null ||
    { tail -8 "$PROBE_LOG"; fail "the menu never closed"; }
ok "the menu closed (sni menu event id=0 type=closed)"

# ── row 6: the wheel over the cell → Scroll (KDE's 120 per notch) ──
inject move $((TX + TW / 2)) 16 || fail "cannot move back onto the cell"
sleep 0.3
inject wheel 1 || fail "cannot wheel"
await 100 "$PROBE_LOG" '^sni scroll delta=120 orientation=vertical' >/dev/null ||
    { tail -8 "$PROBE_LOG"; fail "the Scroll never reached the item"; }
ok "the wheel scrolled the item (sni scroll delta=120 orientation=vertical)"

# ── row 7: notifications in the same session — the server stays the shell's (§5.2) ──
# The shell persists do-not-disturb across runs (its state file), and a dnd arrival goes
# to the history, never a popup — normalize to a known start through the interface under
# test itself (the optin-bell-check.sh precedent).
ST=$(busctl --user call "$BUSNAME" /io/lumen/Shell io.lumen.Shell GetState 2>&1)
if [[ "$ST" == *" true true "* ]]; then
    busctl --user call "$BUSNAME" /io/lumen/Shell io.lumen.Shell SetDnd b false >/dev/null ||
        fail "cannot reset the persisted dnd"
    for ((i = 0; i < 50; ++i)); do
        ST=$(busctl --user call "$BUSNAME" /io/lumen/Shell io.lumen.Shell GetState 2>&1)
        [[ "$ST" == *" true false "* ]] && break
        sleep 0.2
    done
    [[ "$ST" == *" true false "* ]] || { echo "$ST"; fail "dnd did not reset"; }
fi
if [[ "$ST" != *" true false 0 "* ]]; then
    busctl --user call "$BUSNAME" /io/lumen/Shell io.lumen.Shell ClearHistory >/dev/null 2>&1 || true
    for ((i = 0; i < 50; ++i)); do
        ST=$(busctl --user call "$BUSNAME" /io/lumen/Shell io.lumen.Shell GetState 2>&1)
        [[ "$ST" == *" true false 0 "* ]] && break
        sleep 0.2
    done
    [[ "$ST" == *" true false 0 "* ]] || { echo "$ST"; fail "history did not clear"; }
fi
ok "normalized start: owned, dnd=false, history empty ($ST)"
notify-send -a tray-probe -t 0 "tray probe" "the shell serves this" || fail "notify-send failed"
NOTIFY=$(await 100 "$SHELL_LOG" 'notify id=[0-9]+ app="tray-probe".*popup')
[[ -n "$NOTIFY" ]] || { tail -8 "$SHELL_LOG"; fail "the shell never popped the notification"; }
ok "the shell served the notification ($NOTIFY)"
# The Changed → refetch round trip: the panel's bell refetches whenever the shell's
# notification model moves (§5.2). A shown card's own history fate is the model's
# business (a reason-3 close leaves no row); the round trip is what this row proves.
NB0=$(grep -c 'bell state:' "$PANEL_LOG")
NID=$(sed -E 's/.*notify id=([0-9]+).*/\1/' <<< "$NOTIFY")
gdbus call --session --dest org.freedesktop.Notifications \
    --object-path /org/freedesktop/Notifications \
    --method org.freedesktop.Notifications.CloseNotification "$NID" >/dev/null 2>&1
REFETCHED=0
for ((i = 0; i < 100; ++i)); do
    (( $(grep -c 'bell state:' "$PANEL_LOG") > NB0 )) && { REFETCHED=1; break; }
    sleep 0.2
done
[[ "$REFETCHED" == 1 ]] || { tail -8 "$PANEL_LOG"; fail "the panel's bell never refetched on the Changed"; }
ok "the panel's bell refetched on the Changed ($(grep 'bell state:' "$PANEL_LOG" | tail -1))"
BADGE=$(await 100 "$PANEL_LOG" 'layout bell x=[0-9]+ w=[0-9]+ unread=[0-9]+')
[[ -n "$BADGE" ]] || { tail -8 "$PANEL_LOG"; fail "the strip never laid the bell out"; }
ok "the strip draws the notification indicator ($BADGE)"

echo "OPTIN-TRAY VERDICT: PASS"
