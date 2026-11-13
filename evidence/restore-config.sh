#!/usr/bin/env bash
# Restore the owner's config byte-identical and prove it (sha256 + cmp).
set -u
EV="$(cd "$(dirname "$0")" && pwd)/run-blur-session"
CFG="$HOME/.config/lumen/config.toml"
sha256sum "$CFG" | tee "$EV/config-sha256-AFTER-TEST.txt"
cp "$EV/config-BEFORE.toml" "$CFG"
cmp "$EV/config-BEFORE.toml" "$CFG" && echo "cmp: config restored byte-identical"
sha256sum "$CFG" | tee "$EV/config-sha256-RESTORED.txt"
