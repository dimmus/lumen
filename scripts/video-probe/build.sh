#!/usr/bin/env bash
# Build the phase-0 video probe client against the SYSTEM libraries
# (wayland-client, wayland-egl, EGL, GLES, libmpv). Deliberately not part of
# the main CMake build: the phase-0 card keeps this a standalone probe, and
# the binary goes to the non-repo probe dir so the repository never carries
# build products.
#
#   scripts/video-probe/build.sh [OUT_DIR]
#
# Prints the binary path on success. xdg-shell codegen uses the system
# wayland-scanner + wayland-protocols XML, mirroring how a plain Wayland
# client builds outside Lumen's protocol machinery.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
OUT_DIR="${1:-${TMPDIR:-/var/tmp}/lumen-video-probe/build}"
XDG_XML=/usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml

command -v wayland-scanner >/dev/null || { echo "wayland-scanner not found" >&2; exit 2; }
[[ -r "$XDG_XML" ]] || { echo "$XDG_XML not found" >&2; exit 2; }

mkdir -p "$OUT_DIR"
wayland-scanner client-header "$XDG_XML" "$OUT_DIR/xdg-shell.h"
wayland-scanner private-code "$XDG_XML" "$OUT_DIR/xdg-shell.c"

cc -std=gnu11 -Wall -Wextra -O2 -g -I"$OUT_DIR" \
  "$HERE/probe.c" "$OUT_DIR/xdg-shell.c" \
  -o "$OUT_DIR/probe" \
  $(pkg-config --cflags --libs mpv wayland-client wayland-egl egl glesv2)

echo "$OUT_DIR/probe"
