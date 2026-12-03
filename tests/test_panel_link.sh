#!/usr/bin/env bash
# ADR-014 §1.3: the built lumen-panel must not link lx.shell — neither directly nor
# anywhere in its link closure. lx.shell is the privileged shell: the panel binds no
# privileged global, and §1.3 refuses the module edge (the layer graph already refuses
# it at configure time; this pins the artifact the session actually runs). The panel's
# shell-family links are lx.shell.panel (its own module) and lx.shell.shared (what both
# UI processes share); both are allowed.
#
# usage: test_panel_link.sh <path-to-lumen-panel>
set -u
bin="${1:-}"
if [ -z "$bin" ] || [ ! -x "$bin" ]; then
    echo "FAIL: usage: test_panel_link.sh <lumen-panel path> (got '$bin')"
    exit 1
fi

closure="$(ldd "$bin" 2>&1)" || {
    echo "FAIL: ldd failed on $bin:"
    echo "$closure"
    exit 1
}

# The sonames are liblx.shell.so.0.3 etc.: the pattern's tail keeps the shell.panel and
# shell.shared DSOs out of the match.
if echo "$closure" | grep -q 'liblx\.shell\.so\.'; then
    echo "FAIL: lumen-panel links lx.shell:"
    echo "$closure" | grep 'liblx\.shell\.so\.'
    exit 1
fi

if ! echo "$closure" | grep -q 'liblx\.shell\.panel\.so'; then
    echo "FAIL: lumen-panel does not link lx.shell.panel at all (wiring lost?):"
    echo "$closure"
    exit 1
fi

shared="$(echo "$closure" | grep -c 'liblx\.shell\.shared\.so' || true)"
echo "PASS: no lx.shell in lumen-panel's link closure (lx.shell.panel + ${shared} shell.shared DSO(s))"
