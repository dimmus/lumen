#!/usr/bin/env bash
# animations-post-blur-verify, session A (run-anim-live2): live-enable of
# [animations] enabled=true in the four states the diagnosis did NOT cover —
# a fullscreened window, >=4 windows across >=2 workspaces, mid-drag, and the
# combined blur+animations desktop. Blur starts OFF (the diagnosis's conditions);
# it is flipped on live before the combined state (the panel re-creation is the
# panel-blur-fix behavior).
#
# This script only brings the session up (owner's config + Super+F fullscreen
# binding, animations=false, blur=false); the states are then driven through
# anim2-ctl.sh so every probe/toggle is a committed command. Teardown:
# run-anim-live2-finish.sh. Binaries: this worktree's tests-enabled build.
set -u
EV="$(cd "$(dirname "$0")" && pwd)/run-anim-live2"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CFG="$HOME/.config/lumen/config.toml"
mkdir -p "$EV"

bash "$(dirname "$0")/seat-precheck.sh" | tee "$EV/precheck.txt"

cp "$CFG" "$EV/config-BEFORE.toml"
sed -i 's/^\[bindings\]/[bindings]\n"Super+F" = "window.fullscreen-toggle"/' "$CFG"
{ grep -n "^enabled = \|^\[animations\]" "$CFG" | head -2
  grep -n "^blur = \|^\[panel\]" "$CFG" | head -2
  grep -n "Super+F" "$CFG"; } > "$EV/config-edits.txt"

cd "$ROOT"
LUMEN_BUILD_DIR="$ROOT/build/test" setsid ./scripts/run-desktop.sh --join-seat-session \
  -t 1500 --logs "$EV" -- \
  foot -o colors.background=ffffffff -o colors.foreground=000000ff \
    -e bash -c 'seq 1 400; sleep 9999' \
  > "$EV/driver.log" 2>&1 &
echo "launcher pid $!" > "$EV/launcher.pid"

for _ in $(seq 1 3000); do [ -S /run/user/1000/lumen-0 ] && break; sleep 0.01; done
# Wait for the panel's first configure so the desktop is up before driving.
for _ in $(seq 1 600); do grep -q "shell.panel: configure" "$EV/shell.log" 2>/dev/null && break; sleep 0.1; done
echo "session up $(date -Is)"
