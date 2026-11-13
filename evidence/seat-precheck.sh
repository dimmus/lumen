#!/usr/bin/env bash
# Seat discipline pre-check (build-run skill): quiet host, no compositor, no smoke.
set -u
echo "== $(date -Is) =="
echo "loadavg: $(cat /proc/loadavg)"
if grep -ql lumen-composito /proc/[0-9]*/comm 2>/dev/null; then
  echo "FAIL: lumen-compositor running:"; grep -l lumen-composito /proc/[0-9]*/comm
else echo "ok: no lumen-compositor"; fi
if pgrep -f "^bash .*-smoke\.sh" >/dev/null; then echo "FAIL: a smoke is running"; pgrep -af "^bash .*-smoke\.sh";
else echo "ok: no smoke running"; fi
DRM=$(fuser -v /dev/dri/card1 2>&1 | grep -c . || true)
echo "card1 holders: ${DRM}"
loginctl list-sessions --no-pager | head -6
