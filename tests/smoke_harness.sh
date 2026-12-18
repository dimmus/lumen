#!/usr/bin/env bash
# The smoke harness's own plumbing, tested without a seat: binary freshness against a
# synthetic Ninja tree (scripts/build-fresh.sh), injection-node lookup against a sysfs
# fixture (scripts/inject-devices.sh), inject-input.py's key table and pixel mapping,
# uinput-mouse.py's UI_GET_SYSNAME request against the kernel header, _sysname()'s read of
# the kernel's reply over a stand-in fcntl.ioctl, and its sysname-to-evdev-node resolution
# against a sysfs fixture,
# the bench warm-up gate against a fake bench (scripts/bench-warmup.sh), ui-bench.sh's
# --perfetto traced pass against a stand-in bench (a hermetic copy of the script) under
# the real seat broker (scripts/seat-lock.sh), in a lock dir of the fixture's own,
# app-smoke.sh and drag-smoke.sh judge PSI scoping (the judge heredocs extracted, run
# over log dirs of the fixture's own), and optin-check.sh's broker provenance (both capture streams
# tee'd into the evidence dir, against an empty build).
# Everything here is hermetic: no /dev/input, no real build, no compositor — and nothing
# in the host's real lock dir, nothing read about what else runs on the host.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
fails=0
pass() { echo "  ok   $1"; }
fail() { echo "  FAIL $1"; fails=$((fails + 1)); }
check() { # NAME EXPECTED ACTUAL
  [[ "$2" == "$3" ]] && pass "$1" || fail "$1 (want '$2', got '$3')"
}

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

echo "build-fresh.sh — the build system's own up-to-date determination:"
# shellcheck source=../scripts/build-fresh.sh
source "$ROOT/scripts/build-fresh.sh"
T=$TMP/build
mkdir -p "$T/CMakeFiles"
cat >"$T/a.cpp" <<'EOF'
int a();
EOF
cat >"$T/s.cppm" <<'EOF'
export module s;
EOF
echo "project(synthetic)" >"$T/CMakeLists.txt"
echo "# no CONFIGURE_DEPENDS globs here" >"$T/CMakeFiles/VerifyGlobs.cmake"
cat >"$T/build.ninja" <<'EOF'
rule TOUCH
  command = touch $out
rule REGEN
  command = true
  generator = 1
build build.ninja: REGEN | CMakeLists.txt CMakeFiles/VerifyGlobs.cmake
build liba.o: TOUCH a.cpp
build lumen-compositor: TOUCH liba.o
build libshell.o: TOUCH s.cppm
build lumen-shell: TOUCH libshell.o
default lumen-compositor lumen-shell
EOF
ninja -C "$T" >/dev/null 2>&1

build_fresh "$T" lumen-compositor; check "a built tree is fresh" 0 $?
build_fresh "$T" lumen-compositor lumen-shell; check "both targets fresh" 0 $?
build_fresh "$T" no-such-target; check "an unknown target cannot be judged" 2 $?
build_fresh "$TMP/nowhere" lumen-compositor; check "no build dir cannot be judged" 2 $?

touch "$T/s.cppm"
build_fresh "$T" lumen-compositor; check "a file only another binary links is not staleness (the dwfrun-5eff3d6b false trip)" 0 $?
build_fresh "$T" lumen-shell; check "its own binary is stale though" 1 $?
ninja -C "$T" lumen-shell >/dev/null 2>&1

touch "$T/a.cpp"
build_fresh "$T" lumen-compositor; check "a genuinely stale binary fails" 1 $?
ninja -C "$T" lumen-compositor >/dev/null 2>&1

touch "$T/CMakeLists.txt"
build_fresh "$T" lumen-compositor; check "build files newer than the manifest fail (re-run cmake)" 1 $?
# A real regeneration rewrites build.ninja; the synthetic REGEN's command is `true`, so
# touch the manifest where a real one would have been written.
touch "$T/build.ninja"
build_fresh "$T" lumen-compositor lumen-shell; check "fresh again after regenerating" 0 $?

echo "inject-devices.sh — the nodes found by name, env winning:"
# shellcheck source=../scripts/inject-devices.sh
source "$ROOT/scripts/inject-devices.sh"
S=$TMP/sys
mkdir -p "$S/class/input"
mkdev() { # NAME EVENT ABS REL — one input device in the fixture, laid out like sysfs
  local d=$S/class/input/input$2
  mkdir -p "$d/capabilities" "$d/event$2"
  echo "$1" >"$d/name"
  printf '%s\n' "$3" >"$d/capabilities/abs"
  printf '%s\n' "$4" >"$d/capabilities/rel"
  # /sys/class/input/eventN points at the device's event dir, whose device link is the device
  ln -s "input$2/event$2" "$S/class/input/event$2"
  ln -s ../ "$d/event$2/device"
}
mkdev "SynPS/2 Synaptics TouchPad" 9 660800011000003 0
mkdev "Lumen Inject Mouse" 10 3 100          # an older holder's device: wheel only
mkdev "Lumen Inject Mouse" 21 3 103          # re-enumerated, with REL_X/REL_Y
mkdev "AT Translated Set 2 keyboard" 4 0 0

unset LUMEN_INJECT_POINTER LUMEN_INJECT_KEYBOARD LUMEN_INJECT_RELATIVE
inject_pick_devices "$S" "$TMP/dev" >/dev/null
check "pointer: the REL-capable mouse wins over the older same-named one" "$TMP/dev/input/event21" "$POINTER_DEV"
check "relative: the same device (REL_X/REL_Y and wheel)" "$TMP/dev/input/event21" "$RELATIVE_DEV"
check "keyboard: found by name" "$TMP/dev/input/event4" "$KEYBOARD_DEV"

inject_node_has_rel_motion "$TMP/dev/input/event10" "$S"
check "an older mouse has no relative motion" 1 $?
inject_node_has_rel_motion "$TMP/dev/input/event21" "$S"
check "a current mouse has it" 0 $?

LUMEN_INJECT_POINTER=/dev/input/by-hand LUMEN_INJECT_KEYBOARD=/dev/input/by-hand-kbd \
LUMEN_INJECT_RELATIVE=/dev/input/by-hand-rel inject_pick_devices "$S" "$TMP/dev" >/dev/null
check "the environment overrides every node" "/dev/input/by-hand /dev/input/by-hand-kbd /dev/input/by-hand-rel" \
      "$POINTER_DEV $KEYBOARD_DEV $RELATIVE_DEV"
unset LUMEN_INJECT_POINTER LUMEN_INJECT_KEYBOARD LUMEN_INJECT_RELATIVE

rm -rf "$S"
mkdir -p "$S/class/input"
inject_pick_devices "$S" "$TMP/dev" >/dev/null
check "nothing found: the dev VM's nodes" "/dev/input/event2 /dev/input/event1 /dev/input/event3" \
      "$POINTER_DEV $KEYBOARD_DEV $RELATIVE_DEV"

echo "seat-session.sh — the run dir is an argument; the config comes back byte-identical:"
X=$TMP/xdg
mkdir -p "$X/lumen"
printf 'a = 1\n' >"$X/lumen/config.toml"
XDG_CONFIG_HOME=$X bash "$ROOT/scripts/seat-session.sh" config-backup "$TMP/runA" >/dev/null
printf 'a = 2\n' >"$X/lumen/config.toml"          # the first session's edit
# A second session with its own run dir, mid-way: the trampling case.
XDG_CONFIG_HOME=$X bash "$ROOT/scripts/seat-session.sh" config-backup "$TMP/runB" >/dev/null
XDG_CONFIG_HOME=$X bash "$ROOT/scripts/seat-session.sh" config-restore "$TMP/runA" >/dev/null
check "the config is restored byte-identical from its own run dir" "a = 1" "$(cat "$X/lumen/config.toml")"
check "a second session's run dir keeps its own backup" "a = 2" "$(cat "$TMP/runB/config-BEFORE.toml")"
check "the first run dir holds its own artifacts only" \
      "config-BEFORE.toml config-sha256-AFTER-TEST.txt config-sha256-BEFORE.txt config-sha256-RESTORED.txt" \
      "$(ls "$TMP/runA" | tr '\n' ' ' | sed 's/ $//')"
bash "$ROOT/scripts/seat-session.sh" precheck >/dev/null 2>&1
check "a command without its run dir is refused" 2 $?
bash "$ROOT/scripts/seat-session.sh" bogus "$TMP/runA" >/dev/null 2>&1
check "an unknown command is refused" 2 $?

echo "bench-warmup.sh — ui-bench's host warm-up gate against a fake bench:"
# shellcheck source=../scripts/bench-warmup.sh
source "$ROOT/scripts/bench-warmup.sh"
contains() { # NAME TEXT NEEDLE — passes when TEXT contains NEEDLE
  [[ "$2" == *"$3"* ]] && pass "$1" || fail "$1 (missing '$3' in '$2')"
}
# The bench stand-in: each invocation pops the next p50 from $FAKE_SEQ (one line per
# run — probes and warm-up rounds alike, in order) and writes it as the run's S2 frame
# p50 to the --json path; "none" writes a run with no frame samples. $FAKE_LOG records
# "<json basename> <p50>" per run, so the cases can assert the probe/warm interleaving.
FAKE_BIN="$TMP/fake-ui-bench"
cat >"$FAKE_BIN" <<'EOF'
#!/usr/bin/env bash
set -u
json=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --json) json="$2"; shift 2 ;;
    *) shift ;;
  esac
done
p50="$(head -1 "$FAKE_SEQ")"
sed -i 1d "$FAKE_SEQ"
if [[ "$p50" == "none" ]]; then
  printf '[{"scenario": "S2", "stages": {"frame": {"samples": 0, "p50": 0}}}]' >"$json"
else
  printf '[{"scenario": "S1", "stages": {"frame": {"samples": 600, "p50": 9.5}}},\n{"scenario": "S2", "stages": {"frame": {"samples": 6000, "p50": %s}}}]' \
    "$p50" >"$json"
fi
echo "$(basename "$json") $p50" >>"$FAKE_LOG"
EOF
chmod +x "$FAKE_BIN"
FAKE_SEQ="$TMP/seq" FAKE_LOG="$TMP/fake-runs"
export FAKE_SEQ FAKE_LOG
# The gate's context: the globals scripts/ui-bench.sh has set where warm_host runs
# ($runner empty stands for a host without setarch).
BENCH="$FAKE_BIN" runner=() preset=test pin=3 warmup=120 frames="" compare=""
ref="$TMP/ref.json"
printf '[{"scenario": "S2", "stages": {"frame": {"samples": 36000, "p50": 36.74}}}]' >"$ref"
baseline="$ref"

printf '[{"scenario": "S1", "stages": {"frame": {"samples": 600, "p50": 9.5}}},\n{"scenario": "S2", "stages": {"frame": {"samples": 6000, "p50": 41.276}}}]' \
  >"$TMP/extract.json"
check "warm_s2_frame_p50: the S2 frame p50 behind an earlier row" "41.276" \
      "$(warm_s2_frame_p50 "$TMP/extract.json")"
printf '[{"scenario": "S2", "stages": {"frame": {"samples": 0, "p50": 0}}}]' >"$TMP/extract.json"
check "warm_s2_frame_p50: a zero-sample stage reads empty" "" "$(warm_s2_frame_p50 "$TMP/extract.json")"
check "warm_s2_frame_p50: a file that does not exist reads empty" "" \
      "$(warm_s2_frame_p50 "$TMP/no-such-file.json")"

: >"$FAKE_LOG"; printf '36.06\n' >"$FAKE_SEQ"
out="$(warm_host vulkan 2>&1)"; rc=$?
check "a probe at the baseline settles on probe 1" 0 $rc
contains "the settle threshold is 1.15x the baseline (36.74 -> 42.25)" "$out" "settles at <= 42.25"
check "settled on probe 1: one probe, no warm-up round" "probe-1.json 36.06" "$(cat "$FAKE_LOG")"

: >"$FAKE_LOG"; printf '71.0\n40.0\n36.0\n' >"$FAKE_SEQ"
out="$(warm_host vulkan 2>&1)"; rc=$?
check "a slow probe warms one round, then settles" 0 $rc
check "probe and warm-up rounds interleave, bounded (probe, warm, probe)" \
"probe-1.json 71.0
warm-1.json 40.0
probe-2.json 36.0" "$(cat "$FAKE_LOG")"

: >"$FAKE_LOG"; printf 'none\n' >"$FAKE_SEQ"
out="$(warm_host vulkan 2>&1)"; rc=$?
check "a probe with no S2 frame samples fails open (exit 0)" 0 $rc
contains "and says so" "$out" "probe 1 produced no S2 frame samples — measuring anyway"

: >"$FAKE_LOG"; printf '71.0\n70.0\n72.0\n70.0\n73.0\n' >"$FAKE_SEQ"
out="$(warm_host vulkan 2>&1)"; rc=$?
check "three unsettled probes refuse to measure (exit 2)" 2 $rc
contains "the refusal names the pole and the threshold" "$out" \
      "73.0 us against the baseline's 36.74 us (settle threshold 42.25)"
check "refused after 3 probes and 2 warm-up rounds, no more" 5 "$(wc -l <"$FAKE_LOG")"

printf '[{"scenario": "S2", "stages": {"frame": {"samples": 36000, "p50": 20.0}}}]' >"$TMP/ref-fast.json"
compare="$TMP/ref-fast.json"
: >"$FAKE_LOG"; printf '30.0\n' >"$FAKE_SEQ"
out="$(warm_host vulkan "$ref" 2>&1)"; rc=$?
check "an explicit settle reference beats --compare" 0 $rc
contains "its threshold comes from the argument (36.74 -> 42.25), not --compare's 23.00" \
      "$out" "settles at <= 42.25"
check "and settles on probe 1 only against that larger threshold" "probe-1.json 30.0" "$(cat "$FAKE_LOG")"
: >"$FAKE_LOG"; printf '21.0\n' >"$FAKE_SEQ"
out="$(warm_host vulkan 2>&1)"; rc=$?
check "without one, --compare stays the settle reference" 0 $rc
contains "its threshold comes from --compare (20.0 -> 23.00)" "$out" "settles at <= 23.00"
compare=""

printf '[{"scenario": "S5", "stages": {"frame": {"samples": 10, "p50": 3.0}}}]' >"$TMP/ref-no-s2.json"
baseline="$TMP/ref-no-s2.json"
: >"$FAKE_LOG"
out="$(warm_host gl 2>&1)"; rc=$?
check "a reference with no S2 frame p50 skips the warm-up" 0 $rc
contains "and says so" "$out" "no S2 frame p50"
check "skipped: nothing ran" "" "$(cat "$FAKE_LOG")"
baseline="$ref"

echo "ui-bench.sh --perfetto — a traced pass, never a measured one; under the seat broker:"
# A hermetic copy of the script (its ROOT decides where it reads git state and writes
# results) with a stand-in bench that logs the environment it was given and writes a
# minimal valid trace JSON to $LUMEN_TRACE_FILE. ui-bench.sh re-execs its ROOT's
# seat-lock.sh unless LUMEN_SEAT_LOCKED is set (scripts/ui-bench.sh:106-109), so the
# fixture carries a scripts/seat-lock.sh too — the one script it does not copy verbatim.
P=$TMP/perfetto
mkdir -p "$P/scripts" "$P/build" "$P/tests/bench/results" "$P/tests/bench/baseline"
# Verbatim: everything the copy reaches for under $ROOT/scripts/ but seat-lock.sh, the
# wrapper written below (the mechanism guard holds this list to what the copy references).
verbatim="ui-bench.sh bench-warmup.sh inject-input.py inject-devices.sh"
for f in $verbatim; do
  cp "$ROOT/scripts/$f" "$P/scripts/"
done
# The fixture's scripts/seat-lock.sh, where the copied ui-bench.sh re-execs
# `with bench ui-bench.sh -- env LUMEN_SEAT_LOCKED=1 bash …`. A verbatim copy of the
# tree's broker is not hermetic: its preflight greps /proc for compositors and smokes and
# takes the run down with exit 2 when it finds one (scripts/seat-lock.sh:85-127, 327-333),
# and its lock dir is derived from XDG_RUNTIME_DIR (:41) — unset, the host's real one.
# So this is a wrapper: it refuses every runtime dir but the fixture's private one,
# records the argv it was given, and execs a broker with --no-preflight (:309) ahead of the
# `--`: acquire, export, run and release for real, the host-dependent preflight off. The
# fixture's is written in front of the tree's real broker; the hermeticity probes below
# write the same text once more behind a stand-in. The first lines are the harness's own:
# where the private dir, the broker and the argv log are — fixed here, not read back from
# the environment.
SEAT="$P/runtime"                          # the fixture's private XDG_RUNTIME_DIR
BROKER_ARGV="$TMP/perfetto-broker-argv"    # one line per call reaching the wrapper
mkdir -m 700 "$SEAT"
: >"$BROKER_ARGV"
write_seat_lock() { # FILE BROKER — the wrapper, written in front of the broker given
  {
    echo '#!/usr/bin/env bash'
    printf 'private_runtime=%q\n' "$SEAT"
    printf 'broker=%q\n' "$2"
    printf 'argv_log=%q\n' "$BROKER_ARGV"
    cat <<'EOF'
    # Written by tests/smoke_harness.sh for the perfetto fixture's copied ui-bench.sh to
    # re-exec — and once more, behind a stand-in broker, for the harness's own
    # XDG_RUNTIME_DIR-unset probe; see there. The broker runs against the fixture's private
    # lock dir only, with the preflight off. Anything else is refused — exit 2, by name.
    set -u
    if [[ "${XDG_RUNTIME_DIR:-}" != "$private_runtime" ]]; then
      echo "seat-lock.sh (smoke_harness fixture): refusing — XDG_RUNTIME_DIR='${XDG_RUNTIME_DIR:-}' is not the fixture's private runtime dir" >&2
      exit 2
    fi
    printf '%s\n' "$*" >>"$argv_log"
    opts=()
    while [[ $# -gt 0 && "$1" != "--" ]]; do opts+=("$1"); shift; done
    [[ $# -gt 0 ]] || { echo "seat-lock.sh (smoke_harness fixture): no -- before the job" >&2; exit 2; }
    exec "$broker" "${opts[@]}" --no-preflight "$@"
EOF
  } >"$1"
  chmod +x "$1"
}
write_seat_lock "$P/scripts/seat-lock.sh" "$ROOT/scripts/seat-lock.sh"

# Mechanism guard — the fixture is complete and verbatim. Everything the copied ui-bench.sh
# reaches for under $ROOT/scripts/, exec'd or sourced on any path, is staged: the next
# script to gain a re-exec like the seat broker's reds this harness by name, not with 13
# sub-FAILs of exit 127.
refs="$(grep -v '^[[:space:]]*#' "$P/scripts/ui-bench.sh" \
         | grep -oE '\$\{?ROOT\}?/scripts/[A-Za-z0-9._-]+' | sed 's|.*/||' | sort -u)"
missing=""
for name in $refs; do
  [[ -e "$P/scripts/$name" ]] || missing+=" $name"
done
check "staged: every \$ROOT/scripts/ reference of the copied ui-bench.sh ($(echo $refs))" "" "$missing"
altered=""
for f in $verbatim; do
  cmp -s "$ROOT/scripts/$f" "$P/scripts/$f" || altered+=" $f"
done
check "staged verbatim: the tree's scripts byte for byte (seat-lock.sh alone is the wrapper)" "" "$altered"

# A repo of its own: the trace (and JSON) names carry the tree's sha, and the script's
# `git rev-parse` is the first thing set -e would die on outside one.
git -C "$P" init -q -b main
git -C "$P" -c user.email=smoke@harness -c user.name=smoke_harness commit -q --allow-empty -m x
echo "CMAKE_BUILD_TYPE:STRING=Release" >"$P/build/CMakeCache.txt"
FAKE_PLOG="$TMP/perfetto-bench-runs"
export FAKE_PLOG
# The stand-in logs the seat it was given too: locked/class/ticket are what the broker
# exports to a job (scripts/seat-lock.sh:321), held=yes that the ticket it was given is
# the one held in the lock dir at that moment.
cat >"$P/build/lumen-ui-bench" <<'EOF'
#!/usr/bin/env bash
set -u
held="${XDG_RUNTIME_DIR:-}/lumen-seat/held"
printf 'trace=%s events=%s locked=%s class=%s held=%s ticket=%s\n' \
  "${LUMEN_TRACE_FILE:-unset}" "${LUMEN_TRACE_EVENTS:-unset}" \
  "${LUMEN_SEAT_LOCKED:-unset}" "${LUMEN_SEAT_CLASS:-unset}" \
  "$([[ -f "$held" && "$(sed -n 's/^id=//p' "$held")" == "${LUMEN_SEAT_TICKET:-}" ]] && echo yes || echo no)" \
  "${LUMEN_SEAT_TICKET:-unset}" >>"$FAKE_PLOG"
printf '{"displayTimeUnit":"ns","traceEvents":[{"ph":"M","name":"process_name","pid":1,"tid":1,"args":{"name":"lumen-ui-bench"}},{"ph":"X","cat":"bench","name":"S1","ts":1.0,"dur":2.0,"pid":1,"tid":1},{"ph":"C","name":"ui.frame_us","ts":1.0,"pid":1,"tid":1,"args":{"value":42}}]}\n' >"$LUMEN_TRACE_FILE"
EOF
chmod +x "$P/build/lumen-ui-bench"
# The probe's job (below): what a brokered process sees — the ticket held in its lock
# dir, and the three variables the broker exports to it.
cat >"$P/probe-job.sh" <<'EOF'
#!/usr/bin/env bash
set -u
held="$XDG_RUNTIME_DIR/lumen-seat/held"
echo "held: $(sed -n 's/^class=//p' "$held") $(sed -n 's/^owner=//p' "$held")" \
     "same-id-$([[ "$(sed -n 's/^id=//p' "$held")" == "${LUMEN_SEAT_TICKET:-}" ]] && echo yes || echo no)"
echo "job: class=${LUMEN_SEAT_CLASS:-unset} locked=${LUMEN_SEAT_LOCKED:-unset} ticket=${LUMEN_SEAT_TICKET:+set}"
EOF
prun() { # extra ui-bench.sh arguments; rc, the run's output in $TMP/prun.log
  # Outside any broker's environment, as a plain invocation is: ui-bench.sh has to take
  # its own ticket, and only ever in the fixture's private lock dir.
  env -u LUMEN_SEAT_LOCKED -u LUMEN_SEAT_TICKET -u LUMEN_SEAT_CLASS \
    XDG_RUNTIME_DIR="$SEAT" LUMEN_BUILD_DIR="$P/build" \
    bash "$P/scripts/ui-bench.sh" --perfetto --backend vulkan --no-build "$@" >"$TMP/prun.log" 2>&1
}
seat_state() { # the fixture's lock dir: held=<absent|present> queued=<n>
  echo "held=$([[ -e "$SEAT/lumen-seat/held" ]] && echo present || echo absent)" \
       "queued=$(ls -A "$SEAT/lumen-seat/queue" 2>/dev/null | wc -l)"
}
brokered_run() { # the last run, start to end: its proof lines in the run log, then the lock dir
  echo "$(grep -c 'seat-lock: acquired class bench owner ui-bench.sh' "$TMP/prun.log") $(seat_state)"
}
brokered() { # logged bench runs carrying what `with` exports (seat-lock.sh:321), on the ticket held
  grep -c ' locked=1 class=bench held=yes ticket=ticket-[0-9-]*[0-9]$' "$FAKE_PLOG"
}
tickets() { # the distinct ticket ids the logged bench runs were given
  grep -oE 'ticket=ticket-[0-9-]*[0-9]$' "$FAKE_PLOG" | sort -u | wc -l
}

: >"$FAKE_PLOG"
prun; rc=$?
(( rc == 0 )) || cat "$TMP/prun.log"
check "the traced pass runs every scenario and validates each trace" 0 "$rc"
check "one traced invocation per scenario" 4 "$(wc -l <"$FAKE_PLOG")"
contains "the bench got a per-scenario trace path and the event bound" "$(head -1 "$FAKE_PLOG")" \
        "-S1.trace.json events=2000000"
contains "the traces live under results/<machine>-<backend>/" "$(head -1 "$FAKE_PLOG")" \
        "/tests/bench/results/"
contains "each trace is parsed, its spans and counters counted" "$(cat "$TMP/prun.log")" "spans,"
contains "the pass names what it produced" "$(cat "$TMP/prun.log")" "never compared, never a baseline"
check "no baseline written" "" "$(ls "$P/tests/bench/baseline")"

# The broker contract (.zcode/skills/lumen-seat): ui-bench.sh re-execs its ROOT's
# seat-lock.sh as class bench under its own name, the job after a `--`; the broker takes
# a ticket, exports it to the job and releases it on exit.
check "the copied ui-bench.sh hands the re-exec to the fixture's seat-lock.sh: with, class bench, owner ui-bench.sh, --, the job" \
      "with bench ui-bench.sh -- env LUMEN_SEAT_LOCKED=1 bash $P/scripts/ui-bench.sh --perfetto --backend vulkan --no-build" \
      "$(cat "$BROKER_ARGV")"
check "every scenario ran brokered: LUMEN_SEAT_LOCKED=1, LUMEN_SEAT_CLASS=bench, the ticket held in the private lock dir" \
      4 "$(brokered)"
check "one ticket for the whole pass" 1 "$(tickets)"
check "brokered, and released on exit: the broker's proof line in the run log, the private lock dir free after" \
      "1 held=absent queued=0" "$(brokered_run)"
check "the preflight is off in the fixture: the run log reads nothing about the host" "" \
      "$(grep -E 'loadavg:|compositor, no smoke|preflight' "$TMP/prun.log")"
# Seat provenance (the run's own artifacts, not just the invocation's capture): the
# broker prints its acquired line inside the broker process, before the re-exec'd body
# runs, so ui-bench.sh echoes it itself — the body's spacing (owner=, ticket=), which no
# broker line matches.
contains "the body echoes the seat provenance into the captured output itself" \
  "$(cat "$TMP/prun.log")" "seat-lock: acquired owner=ui-bench.sh ticket=ticket-"

prun --update-baseline
check "--update-baseline is refused from a traced run" 2 $?
prun --client
check "--client is refused (per-process trace files)" 2 $?
prun --e2e
check "--e2e is refused" 2 $?
prun --compare "$TMP/ref.json"
check "--compare is refused (a traced pass feeds no comparison)" 2 $?
check "a refused run is brokered and released the same" "1 held=absent queued=0" "$(brokered_run)"

: >"$FAKE_PLOG"
prun; rc=$?
(( rc == 0 )) || cat "$TMP/prun.log"
check "a second traced run of the same tree still passes" 0 "$rc"
check "its traces take the -2 suffix, the first run's kept" 4 \
      "$(ls "$P"/tests/bench/results/*-vulkan/*-2-S*.trace.json 2>/dev/null | wc -l)"
check "eight trace files in total (two runs, four scenarios each)" 8 \
      "$(ls "$P"/tests/bench/results/*-vulkan/*.trace.json 2>/dev/null | wc -l)"
check "the second pass brokered and released the same" "1 held=absent queued=0" "$(brokered_run)"

# The same pass started from inside an outer broker's environment (a gate wrapped in
# `seat-lock.sh with`): nothing of the outer ticket reaches the fixture — the pass takes
# its own, as above.
: >"$FAKE_PLOG"
LUMEN_SEAT_LOCKED=1 LUMEN_SEAT_TICKET=ticket-outer LUMEN_SEAT_CLASS=smoke prun; rc=$?
(( rc == 0 )) || cat "$TMP/prun.log"
check "an outer brokered environment changes nothing: the pass still brokers itself and runs" 0 "$rc"
check "on its own ticket and class — none of the outer one's" 4 "$(brokered)"
check "brokered and released the same" "1 held=absent queued=0" "$(brokered_run)"

# The chain apart from ui-bench.sh: a job the wrapper is given runs under the tree's real
# broker, which holds the ticket in the private lock dir while it runs — the very id the
# job was given — and leaves nothing behind. The first row is the job's exit status alone;
# which broker ran it is the second row's to prove (a stand-in that only exports the
# three variables exits 0 as well).
XDG_RUNTIME_DIR="$SEAT" bash "$P/scripts/seat-lock.sh" with smoke harness-probe -- \
  bash "$P/probe-job.sh" >"$TMP/probe.log" 2>&1; rc=$?
check "a job through the fixture's seat-lock.sh runs, exit 0 — that it ran under the tree's real broker is the next row's proof" 0 "$rc"
check "the ticket is held in the private lock dir while the job runs, the one it was given" \
      "held: smoke harness-probe same-id-yes
job: class=smoke locked=1 ticket=set" "$(grep -v '^seat-lock:' "$TMP/probe.log")"
check "and released after it" "held=absent queued=0" "$(seat_state)"

# Hermeticity: the wrapper serves its private runtime dir only. XDG_RUNTIME_DIR unset is
# the case to refuse hardest — the tree's broker would then derive the host's real lock
# dir (scripts/seat-lock.sh:41), where a seat job of the host's may hold a ticket: this
# ctest takes none there, asserts nothing about it — and must not get there even when the
# guard under test is broken. So that one probe never has the tree's broker behind the
# wrapper it runs: it runs the wrapper's twin, the same text written a second time behind
# a stand-in broker that records the call and exits 99. The foreign-dir probe runs the
# fixture's own wrapper: its runtime dir is the harness's, so a broken guard would lock
# only there.
STANDIN="$TMP/broker-stand-in"             # the twin's broker: records the call, exits 99
REACHED="$TMP/broker-stand-in-reached"
{
  echo '#!/usr/bin/env bash'
  printf 'reached=%q\n' "$REACHED"
  echo 'echo "stand-in broker reached: $*" >>"$reached"'
  echo 'exit 99'
} >"$STANDIN"
chmod +x "$STANDIN"
: >"$REACHED"
write_seat_lock "$TMP/seat-lock-twin.sh" "$STANDIN"
guard() { # WRAPPER "": XDG_RUNTIME_DIR unset; else that dir → rc, the output in $TMP/guard.log
  if [[ -z "$2" ]]; then
    env -u XDG_RUNTIME_DIR bash "$1" with smoke harness-probe -- true
  else
    XDG_RUNTIME_DIR="$2" bash "$1" with smoke harness-probe -- true
  fi >"$TMP/guard.log" 2>&1
}
: >"$BROKER_ARGV"
guard "$P/scripts/seat-lock.sh" "$TMP/xdg-foreign"; rc=$?
check "XDG_RUNTIME_DIR elsewhere: refused (exit 2)" 2 "$rc"
contains "and says so" "$(cat "$TMP/guard.log")" "is not the fixture's private runtime dir"
guard "$TMP/seat-lock-twin.sh" ""; rc=$?
check "XDG_RUNTIME_DIR unset: refused (exit 2), probed on the wrapper's twin — behind the tree's broker it would mean the host's real lock dir" \
      2 "$rc"
contains "and says so" "$(cat "$TMP/guard.log")" "is not the fixture's private runtime dir"
check "a refused call reaches no broker: nothing locked, nothing logged" "" \
      "$(ls -A "$TMP/xdg-foreign" 2>/dev/null)$(cat "$BROKER_ARGV")$(cat "$REACHED")"

echo "drag-smoke.sh — the ticket provenance reaches the run's own run.log, through the tee:"
# The tee'd smokes (drag-smoke.sh, app-smoke.sh) echo the seat provenance only past
# `exec > >(tee "$RUN_LOG")` — before it, the line lands on the terminal only and the
# run's artifact carries no ticket (the broker-line-strike family). A run that cannot
# even start exercises exactly that ordering: staged like the perfetto fixture (the
# wrapper in front of the tree's real broker with --no-preflight, the private runtime
# dir), with LUMEN_BUILD_DIR at the fixture's build — no lumen-compositor there, so the
# body exits 2 right after the redirect.
verbatim="drag-smoke.sh build-fresh.sh inject-devices.sh inject-input.py"
for f in $verbatim; do
  cp "$ROOT/scripts/$f" "$P/scripts/$f"
done
refs="$(grep -v '^[[:space:]]*#' "$P/scripts/drag-smoke.sh" \
        | grep -oE '\$\{?ROOT\}?/scripts/[A-Za-z0-9._-]+' | sed 's|.*/||' | sort -u)"
missing=""
for name in $refs; do
  [[ -e "$P/scripts/$name" ]] || missing+=" $name"
done
check "staged: every \$ROOT/scripts/ reference of the copied drag-smoke.sh ($(echo $refs))" "" "$missing"
altered=""
for f in $verbatim; do
  cmp -s "$ROOT/scripts/$f" "$P/scripts/$f" || altered+=" $f"
done
check "staged verbatim: the tree's scripts byte for byte (seat-lock.sh alone is the wrapper)" "" "$altered"
DRAG_LOGS="$TMP/drag-logs"
env -u LUMEN_SEAT_LOCKED -u LUMEN_SEAT_TICKET -u LUMEN_SEAT_CLASS \
  XDG_RUNTIME_DIR="$SEAT" LUMEN_BUILD_DIR="$P/build" \
  bash "$P/scripts/drag-smoke.sh" --logs "$DRAG_LOGS" >"$TMP/drag.log" 2>&1; rc=$?
check "a drag-smoke run without binaries cannot run (exit 2)" 2 "$rc"
contains "and says so" "$(cat "$TMP/drag.log")" "is missing"
check "run.log — the tee'd artifact — carries exactly one acquired line, the body's own echo; the broker's line predates the redirect and never gets there" \
      1 "$(grep -c "seat-lock: acquired owner=drag-smoke.sh ticket=ticket-" "$DRAG_LOGS/run.log")"
check "and the broker released the seat" "held=absent queued=0" "$(seat_state)"

echo "input-smoke.sh and vkmark-bench.sh — ticket provenance reaches run.log through the tee:"
for script_name in input-smoke.sh vkmark-bench.sh; do
  cp "$ROOT/scripts/$script_name" "$P/scripts/$script_name"
  check "staged verbatim: $script_name byte for byte" "" "$(cmp -s "$ROOT/scripts/$script_name" "$P/scripts/$script_name" || echo "$script_name")"
  refs="$(grep -v '^[[:space:]]*#' "$P/scripts/$script_name" \
           | grep -oE '\$\{?ROOT\}?/scripts/[A-Za-z0-9._-]+' | sed 's|.*/||' | sort -u)"
  missing=""
  for name in $refs; do
    [[ -e "$P/scripts/$name" ]] || missing+=" $name"
  done
  check "staged: every \$ROOT/scripts/ reference of $script_name ($(echo $refs))" "" "$missing"
done
INPUT_LOGS="$TMP/input-logs"
env -u LUMEN_SEAT_LOCKED -u LUMEN_SEAT_TICKET -u LUMEN_SEAT_CLASS \
  XDG_RUNTIME_DIR="$SEAT" LUMEN_BUILD_DIR="$P/build" LUMEN_LOG_DIR="$INPUT_LOGS" \
  bash "$P/scripts/input-smoke.sh" 1 >"$TMP/input.log" 2>&1; rc=$?
check "input-smoke without binaries exits 1" 1 "$rc"
check "input-smoke run.log carries exactly one acquired line" \
      1 "$(grep -c "seat-lock: acquired owner=input-smoke.sh ticket=ticket-" "$INPUT_LOGS/run.log")"
check "input-smoke releases the seat" "held=absent queued=0" "$(seat_state)"
VK_LOGS="$TMP/vkmark-logs"
env -u LUMEN_SEAT_LOCKED -u LUMEN_SEAT_TICKET -u LUMEN_SEAT_CLASS \
  XDG_RUNTIME_DIR="$SEAT" LUMEN_BUILD_DIR="$P/build" \
  bash "$P/scripts/vkmark-bench.sh" --logs "$VK_LOGS" >"$TMP/vkmark.log" 2>&1; rc=$?
check "vkmark-bench without binaries/vkmark exits 2" 2 "$rc"
check "vkmark-bench run.log carries exactly one acquired line" \
      1 "$(grep -c "seat-lock: acquired owner=vkmark-bench.sh ticket=ticket-" "$VK_LOGS/run.log")"
check "vkmark-bench releases the seat" "held=absent queued=0" "$(seat_state)"

echo "app-smoke.sh — the judge scopes staged-under-budget PSI warns (the extracted judge over fixture log dirs):"
# The judge python is the smoke's one <<'PY' heredoc, extracted and run exactly as the
# smoke runs it (same argv), over a log dir of the fixture's own: an empty one passes
# (every scenario row is scoped to its scenario), so each case below is exactly one warn
# line in compositor.log against the whole judge. The rule (2026-11-30, the harness-cgroup
# PSI family): a [WARN] compositor.memory critical-pressure line whose own staged-of-budget
# figures say staged <= 25% of the stated budget is scoped — not in the row's errors, it is
# recorded as a WARN with the figures and, when the line names one, the source cgroup; the
# warn stays verbatim in compositor.log. Over budget, unparseable, or any other warning
# still fails the run — and an [ERROR]-prefixed critical-pressure line does too, even with
# staged 0: the elif's startswith("[WARN]") guard is what keeps it out of the scoping
# branch (the regex would parse it all the same), and the error case below pins that guard.
JUDGE="$TMP/app-smoke-judge.py"
jstart=$(grep -n "^python3 -I - .*<<'PY'$" "$ROOT/scripts/app-smoke.sh" | cut -d: -f1)
# The extraction pairs the judge heredoc's single start line with the last ^PY$ in the
# script, both into arithmetic below: a second <<'PY' heredoc (or none) must stop here
# loudly, not hand "N\nM" to $(( )) and let every judge case fail on an empty file.
[[ "$jstart" =~ ^[0-9]+$ ]] || { fail "app-smoke.sh is expected to hold exactly one <<'PY' heredoc (the judge), found '$(printf '%s ' $jstart)'; update this extraction"; exit 1; }
jend=$(grep -n "^PY$" "$ROOT/scripts/app-smoke.sh" | tail -1 | cut -d: -f1)
sed -n "$((jstart + 1)),$((jend - 1))p" "$ROOT/scripts/app-smoke.sh" >"$JUDGE"
judge() { # LOGDIR — rc in $?, the verdict table in $TMP/judge-out
  python3 -I "$JUDGE" "$1" 0 text /dev/input/event10 /dev/input/event4 3200 1800 \
    /dev/input/event21 1.0 "" >"$TMP/judge-out" 2>&1
}
clean_row() { sed -n 's/^\(PASS\|FAIL\)  run: clean log.*/\1/p' "$TMP/judge-out"; }
jcase() { # NAME COMPOSITOR-LOG-LINE — one judge case over a fresh log dir
  rm -rf "$TMP/jlog"; mkdir -p "$TMP/jlog"
  printf '%s\n' "$2" >"$TMP/jlog/compositor.log"
  judge "$TMP/jlog"
}
PSI_UNDER='[WARN] compositor.memory: critical pressure (source session-2.scope) — evicting caches (staged 512 KiB of 262144 budget, gpu 100 KiB of 8388608)'
PSI_AT25='[WARN] compositor.memory: critical pressure — evicting caches (staged 65536 KiB of 262144 budget, gpu 100 KiB of 8388608)'
PSI_OVER='[WARN] compositor.memory: critical pressure — evicting caches (staged 65537 KiB of 262144 budget, gpu 100 KiB of 8388608)'
PSI_ERROR='[ERROR] compositor.memory: critical pressure — evicting caches (staged 0 KiB of 262144 budget, gpu 100 KiB of 8388608)'
PSI_OLD='[WARN] compositor.memory: critical pressure — evicting caches (staged 512 KiB of 262144 budget, gpu 100 KiB of 8388608)'
PSI_OTHER='[WARN] compositor.compositor: something unattributed went sideways in a late frame'

rm -rf "$TMP/jlog"; mkdir -p "$TMP/jlog"
judge "$TMP/jlog"
check "an empty log dir passes the judge (the fixture's control)" 0 "$?"
check "and its clean-log row PASSES" PASS "$(clean_row)"

jcase under "$PSI_UNDER"
check "a staged-under-budget PSI warn does not fail the run" 0 "$?"
check "the clean-log row still PASSES" PASS "$(clean_row)"
check "the scoping is a WARN row carrying the figures and the source cgroup" \
      "staged 512 KiB of 262144 budget, source session-2.scope" \
      "$(sed -n 's/.*\(staged 512 KiB of 262144 budget, source session-2.scope\).*/\1/p' "$TMP/judge-out" | head -1)"
check "the warn stays verbatim in compositor.log (judge scoping, never log suppression)" 1 \
      "$(grep -c 'critical pressure (source session-2.scope)' "$TMP/jlog/compositor.log")"

jcase at25 "$PSI_AT25"
check "staged at exactly 25% of budget is still scoped" 0 "$?"
check "at the boundary the clean-log row PASSES" PASS "$(clean_row)"

jcase over "$PSI_OVER"
check "one KiB past 25% fails the run" 1 "$?"
check "and the clean-log row FAILs" FAIL "$(clean_row)"

jcase error "$PSI_ERROR"
check "an [ERROR]-prefixed critical-pressure line fails even with staged 0 (the WARN guard holds)" 1 "$?"
check "and the clean-log row FAILs on it too" FAIL "$(clean_row)"

jcase old "$PSI_OLD"
check "an old-log warn without the source still parses its figures and is scoped" 0 "$?"
check "the WARN row then names the figures only" \
      "staged 512 KiB of 262144 budget; 1 warn(s) stay verbatim in compositor.log" \
      "$(sed -n 's/.*\(staged 512 KiB of 262144 budget; 1 warn(s) stay verbatim in compositor.log\).*/\1/p' "$TMP/judge-out" | head -1)"

jcase other "$PSI_OTHER"
check "a non-matching warn still fails the run" 1 "$?"
check "and the clean-log row FAILs on it too" FAIL "$(clean_row)"

echo "drag-smoke.sh — the judge scopes staged-under-budget PSI warns identically (extracted judge over fixture log dirs):"
# Same rule and fixture lines as app-smoke.sh above, against drag-smoke.sh's own <<'PY'
# verdict heredoc. Empty scenarios.jsonl makes the scenario rows fail overall, so each case
# checks the clean-log row ('run: no error/warning, clean exit, console text') and the
# scoped WARN row directly — including PSI_ERROR with staged 0 to pin the [WARN] guard.
DJUDGE="$TMP/drag-smoke-judge.py"
djstart=$(grep -n "^python3 -I - .*<<'PY'$" "$ROOT/scripts/drag-smoke.sh" | cut -d: -f1)
# As above: exactly one <<'PY' heredoc expected, loudly asserted, not multi-line arithmetic.
[[ "$djstart" =~ ^[0-9]+$ ]] || { fail "drag-smoke.sh is expected to hold exactly one <<'PY' heredoc (the verdict judge), found '$(printf '%s ' $djstart)'; update this extraction"; exit 1; }
djend=$(grep -n "^PY$" "$ROOT/scripts/drag-smoke.sh" | tail -1 | cut -d: -f1)
sed -n "$((djstart + 1)),$((djend - 1))p" "$ROOT/scripts/drag-smoke.sh" >"$DJUDGE"
djudge() { # LOGDIR — verdict table in $TMP/djudge-out
  python3 -I "$DJUDGE" "$1" 60000 0 0 text /dev/input/event10 /dev/input/event4 \
    >"$TMP/djudge-out" 2>&1 || true
}
drag_clean_row() { sed -n 's/^\(PASS\|FAIL\)  run: no error\/warning.*/\1/p' "$TMP/djudge-out"; }
drag_psi_rows() { grep -c '^WARN  run: PSI critical warns scoped' "$TMP/djudge-out"; }
djcase() { # NAME COMPOSITOR-LOG-LINE — one drag-smoke judge case over a fresh log dir
  rm -rf "$TMP/djlog"; mkdir -p "$TMP/djlog"
  for f in compositor.log square1.log square2.log inject.jsonl scenarios.jsonl watch.jsonl; do
    : >"$TMP/djlog/$f"
  done
  [[ -n "$2" ]] && printf '%s\n' "$2" >"$TMP/djlog/compositor.log"
  djudge "$TMP/djlog"
}

djcase empty ""
check "drag-smoke: an empty compositor.log PASSES the clean-log row (control)" PASS "$(drag_clean_row)"
check "drag-smoke: and emits no PSI scoped WARN row" 0 "$(drag_psi_rows)"

djcase under "$PSI_UNDER"
check "drag-smoke: a staged-under-budget PSI warn keeps the clean-log row PASS" PASS "$(drag_clean_row)"
check "drag-smoke: emits the PSI scoped WARN row" 1 "$(drag_psi_rows)"
check "drag-smoke: the WARN row carries the figures and source cgroup" \
      "staged 512 KiB of 262144 budget, source session-2.scope" \
      "$(sed -n 's/.*\(staged 512 KiB of 262144 budget, source session-2.scope\).*/\1/p' "$TMP/djudge-out" | head -1)"
check "drag-smoke: the warn stays verbatim in compositor.log" 1 \
      "$(grep -c 'critical pressure (source session-2.scope)' "$TMP/djlog/compositor.log")"

djcase at25 "$PSI_AT25"
check "drag-smoke: staged at exactly 25% of budget keeps the clean-log row PASS" PASS "$(drag_clean_row)"
check "drag-smoke: and emits the PSI scoped WARN row at the boundary" 1 "$(drag_psi_rows)"

djcase over "$PSI_OVER"
check "drag-smoke: one KiB past 25% FAILs the clean-log row" FAIL "$(drag_clean_row)"
check "drag-smoke: and emits no PSI scoped WARN row" 0 "$(drag_psi_rows)"

djcase error "$PSI_ERROR"
check "drag-smoke: an [ERROR]-prefixed critical-pressure line FAILs even with staged 0 (the WARN guard holds)" \
      FAIL "$(drag_clean_row)"
check "drag-smoke: and emits no PSI scoped WARN row for [ERROR]" 0 "$(drag_psi_rows)"

djcase old "$PSI_OLD"
check "drag-smoke: an old-log warn without source keeps the clean-log row PASS" PASS "$(drag_clean_row)"
check "drag-smoke: the WARN row then names the figures only" \
      "staged 512 KiB of 262144 budget; 1 warn(s) stay verbatim in compositor.log" \
      "$(sed -n 's/.*\(staged 512 KiB of 262144 budget; 1 warn(s) stay verbatim in compositor.log\).*/\1/p' "$TMP/djudge-out" | head -1)"

djcase other "$PSI_OTHER"
check "drag-smoke: a non-matching warn FAILs the clean-log row" FAIL "$(drag_clean_row)"
check "drag-smoke: and emits no PSI scoped WARN row" 0 "$(drag_psi_rows)"

echo "optin-check.sh — the ticket provenance lands in the evidence dir, whatever the checks do:"
# The t5 optin's tickets were session-observed only: the ad-hoc script's stdout went
# unredirected, and the broker's acquired line predates any capture (it goes to stderr
# inside cmd_acquire, scripts/seat-lock.sh:218; cmd_with re-echoes the ticket on failure
# only, scripts/seat-lock.sh:319). The committed script captures both streams itself:
# outside a broker lock it re-execs under the tree's broker, tee'ing stdout into
# optin-check.out and stderr — the broker's acquired line among it (the release is
# silent on success, scripts/seat-lock.sh:337) — into optin-broker.log of the evidence
# dir. Staged like the drag fixture (the wrapper in front of the tree's real broker
# with --no-preflight, the private runtime dir), with no binaries at all: the body
# fails fast at its binary check, before anything seat-touching, and what the run
# leaves behind is exactly the provenance.
cp "$ROOT/scripts/optin-check.sh" "$P/scripts/optin-check.sh"
altered=""
for f in optin-check.sh; do
  cmp -s "$ROOT/scripts/$f" "$P/scripts/$f" || altered+=" $f"
done
check "staged verbatim: the tree's optin-check.sh byte for byte" "" "$altered"
refs="$(grep -v '^[[:space:]]*#' "$P/scripts/optin-check.sh" \
         | grep -oE '\$\{?ROOT\}?/scripts/[A-Za-z0-9._-]+' | sed 's|.*/||' | sort -u)"
missing=""
for name in $refs; do
  [[ -e "$P/scripts/$name" ]] || missing+=" $name"
done
check "staged: every \$ROOT/scripts/ reference of the copied optin-check.sh ($(echo $refs))" "" "$missing"
OPTIN_LOGS="$TMP/optin-logs"
env -u LUMEN_SEAT_LOCKED -u LUMEN_SEAT_TICKET -u LUMEN_SEAT_CLASS \
  XDG_RUNTIME_DIR="$SEAT" bash "$P/scripts/optin-check.sh" "$P" "$OPTIN_LOGS" \
  >"$TMP/optin.log" 2>&1
rc=$?
check "an optin run without binaries cannot run (exit 1)" 1 "$rc"
contains "and says so" "$(cat "$OPTIN_LOGS/optin-check.out")" "OPTIN FAIL: no binaries at"
check "the broker's acquired line is on disk in the evidence dir, exactly once" 1 \
      "$(grep -c 'seat-lock: acquired class smoke owner optin-check.sh ticket ticket-' "$OPTIN_LOGS/optin-broker.log")"
check "the body's ticket echo ties the verdicts to the ticket the broker held" \
      "$(sed -n 's/^seat-lock: acquired .* ticket //p' "$OPTIN_LOGS/optin-broker.log")" \
      "$(sed -n 's/^optin: seat ticket //p' "$OPTIN_LOGS/optin-check.out" | cut -d' ' -f1)"
check "and the seat is free again" "held=absent queued=0" "$(seat_state)"

echo "diff-hygiene.sh — touched-lines clang-format, no top-level local error, no temp-file leak:"
H="$TMP/hygiene-repo"
HTMP="$TMP/hygiene-tmp"
mkdir -p "$H" "$HTMP"
cp "$ROOT/.clang-format" "$H/.clang-format"
git -C "$H" init -q -b main
printf 'int   dirty_preexisting=1;\nint ok = 2;\n' >"$H/sample.cpp"
git -C "$H" add .clang-format sample.cpp
git -C "$H" -c user.email=smoke@harness -c user.name=smoke_harness commit -q -m base
# Cleanly formatted touch on a file with pre-existing drift outside the diff must PASS
# with zero stderr 'local:' errors and zero leaked diff-hygiene-fmt.* files.
printf 'int   dirty_preexisting=1;\nint ok = 2;\nint added_clean = 3;\n' >"$H/sample.cpp"
(cd "$H" && TMPDIR="$HTMP" bash "$ROOT/scripts/diff-hygiene.sh" HEAD >"$TMP/hyg-clean.out" 2>"$TMP/hyg-clean.err"); rc=$?
check "clean touched line on a dirty file PASSES diff-hygiene.sh" 0 "$rc"
check "no bash 'local:' stderr error on clean run" 0 "$(grep -c 'local:' "$TMP/hyg-clean.err")"
check "no leaked diff-hygiene-fmt.* temp file on clean run" 0 "$(find "$HTMP" -name 'diff-hygiene-fmt.*' | wc -l)"
# Unformatted touched line must FAIL and still leak zero temp files.
printf 'int   dirty_preexisting=1;\nint ok = 2;\nint   added_dirty=3;\n' >"$H/sample.cpp"
(cd "$H" && TMPDIR="$HTMP" bash "$ROOT/scripts/diff-hygiene.sh" HEAD >"$TMP/hyg-bad.out" 2>"$TMP/hyg-bad.err"); rc=$?
check "unformatted touched line FAILS diff-hygiene.sh" 1 "$rc"
contains "reports the offending file" "$(cat "$TMP/hyg-bad.err")" "sample.cpp"
check "no leaked diff-hygiene-fmt.* temp file on failing run" 0 "$(find "$HTMP" -name 'diff-hygiene-fmt.*' | wc -l)"
# Untracked unformatted C++ file must FAIL (whole body checked).
git -C "$H" checkout -q -- sample.cpp
printf 'int   brand_new_bad=4;\n' >"$H/new_file.cpp"
(cd "$H" && TMPDIR="$HTMP" bash "$ROOT/scripts/diff-hygiene.sh" HEAD >"$TMP/hyg-new.out" 2>"$TMP/hyg-new.err"); rc=$?
check "unformatted newly added C++ file FAILS diff-hygiene.sh" 1 "$rc"
contains "names the new file" "$(cat "$TMP/hyg-new.err")" "new_file.cpp"
check "no leaked diff-hygiene-fmt.* temp file after new-file check" 0 "$(find "$HTMP" -name 'diff-hygiene-fmt.*' | wc -l)"

echo "classify-change.py — SEAT_SURFACE prefix completeness and positional repo CLI:"
python3 -I - "$ROOT/scripts/classify-change.py" "$H" <<'PY'
import importlib.util, json, subprocess, sys

spec = importlib.util.spec_from_file_location("classify_change", sys.argv[1])
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)

fails = 0
def check(name, want, got):
    global fails
    print(f"  {'ok  ' if want == got else 'FAIL'} {name}" + ("" if want == got else f" (want {want!r}, got {got!r})"))
    fails += want != got

for path in (
    "modules/lx.shell.policy/policy.cppm",
    "modules/lx.compositor.xwayland/xwayland.cppm",
    "modules/lx.shell.panel/app.cppm",
    "modules/lx.shell.shared/user_bus.cppm",
    "executables/lumen-panel/main.cpp",
):
    v = m.classify([path], "notebook")
    check(f"{path} classifies seat-surface", True, "seat-surface" in v["classes"])
    check(f"{path} requires smokes", True, v["required"]["smokes"])

r = subprocess.run([sys.executable, "-I", sys.argv[1], sys.argv[2]], capture_output=True, text=True)
check("positional REPO invocation exits 0", 0, r.returncode)
parsed = json.loads(r.stdout) if r.returncode == 0 else {}
check("positional REPO returns valid JSON with required map", True, isinstance(parsed.get("required"), dict))

r_bad = subprocess.run([sys.executable, "-I", sys.argv[1], sys.argv[2], "--repo", "/"], capture_output=True, text=True)
check("conflicting positional REPO and --repo exits 2", 2, r_bad.returncode)

sys.exit(1 if fails else 0)
PY
cl_rc=$?
(( cl_rc == 0 )) || fails=$((fails + 1))

echo "inject-input.py — the key table and the pixel mapping:"
python3 -I - "$ROOT/scripts/inject-input.py" <<'PY'
import importlib.util, re, sys

spec = importlib.util.spec_from_file_location("inject_input", sys.argv[1])
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)  # only definitions: main() runs under __name__ == "__main__"

fails = 0

def check(name, want, got):
    global fails
    print(f"  {'ok  ' if want == got else 'FAIL'} {name}" + ("" if want == got else f" (want {want!r}, got {got!r})"))
    fails += want != got

check("KEY_EQUAL is evdev 13", 13, m.KEYS["KEY_EQUAL"])
try:
    codes = {}
    with open("/usr/include/linux/input-event-codes.h", encoding="utf-8") as f:
        for line in f:
            mm = re.match(r"#define (KEY_\w+)\s+(\d+)", line)
            if mm and not mm.group(1).endswith(("_MIN", "_MAX")):
                codes[mm.group(1)] = int(mm.group(2))
    bad = {k: (v, codes.get(k)) for k, v in m.KEYS.items() if codes.get(k) != v}
    check("every name carries its kernel evdev code", {}, bad)
except FileNotFoundError:
    print("  .    (no kernel header to check the table against)")

def mapped(inj, extent):
    """(px -> device value -> the pixel libinput floors it into), for one axis."""
    lo, hi = inj.range[0]
    def pixel(px):
        v = inj.to_device(px, extent, 0)
        return int((v - lo) * extent / (hi - lo + 1))
    return pixel

# The virtual mouse's 1:1 axes: every pixel must map to itself (pixel 1749 used to come
# out as 1750, and half the injected positions landed on a neighbour).
inj = m.Injector("p", "k", None, "")
inj.range = [(0, 3199), (0, 1799)]
one_to_one = mapped(inj, 3200)
bad = [px for px in range(3200) if one_to_one(px) != px]
check("a 1:1 axis hits every pixel exactly", [], bad[:5])
check("a 1:1 axis keeps fractional positions in their pixel", 1603, one_to_one(1603.33))

# The VMware-style fine axis: unchanged, the pixel aimed at.
inj.range = [(0, 65535), (0, 65535)]
fine = mapped(inj, 1914)
bad = [px for px in range(0, 1914, 7) if fine(px) != px]
check("a fine axis still hits the pixel aimed at", [], bad[:5])

# Consecutive hover pixels must stay distinct writes on a 1:1 device.
inj.range = [(0, 3199), (0, 1799)]
distinct = {inj.to_device(px, 3200, 0) for px in range(880, 884)}
check("consecutive pixels are distinct writes", 4, len(distinct))

sys.exit(1 if fails else 0)
PY
ab=$?
(( ab == 0 )) || fails=$((fails + 1))

echo "uinput-mouse.py — UI_GET_SYSNAME is the kernel's request; a sysname resolves to its evdev node:"
python3 -I - "$ROOT/scripts/uinput-mouse.py" "$TMP/uinput-mouse" <<'PY'
import errno, importlib.util, os, re, sys, threading, types

spec = importlib.util.spec_from_file_location("uinput_mouse", sys.argv[1])
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)  # only definitions: main() runs under __name__ == "__main__"

fails = 0

def check(name, want, got):
    global fails
    print(f"  {'ok  ' if want == got else 'FAIL'} {name}" + ("" if want == got else f" (want {want!r}, got {got!r})"))
    fails += want != got

def ioc(direction, kind, nr, size):  # <asm-generic/ioctl.h>'s _IOC; _IOC_READ is 2
    return (direction << 30) | (size << 16) | (kind << 8) | nr

# The request against the kernel's own definition: linux/uinput.h gives the type and the
# number. The nr 60 the script carried until 2026-12-18 matches nothing there, so the
# ioctl always failed and the script lived on its by-name fallback alone.
try:
    with open("/usr/include/linux/uinput.h", encoding="utf-8") as f:
        header = f.read()
except FileNotFoundError:
    print("  ok   UI_GET_SYSNAME (skipped: no /usr/include/linux/uinput.h to compare against)")
else:
    base = re.search(r"#define\s+UINPUT_IOCTL_BASE\s+'(.)'", header)
    sysname = re.search(r"#define\s+UI_GET_SYSNAME\s*\(\s*len\s*\)\s*_IOC\s*\(\s*_IOC_READ\s*,"
                        r"\s*UINPUT_IOCTL_BASE\s*,\s*(\d+)\s*,\s*len\s*\)", header)
    if base and sysname:
        check("UI_GET_SYSNAME is the kernel's request (nr from linux/uinput.h, 64-byte width)",
              ioc(2, ord(base.group(1)), int(sysname.group(1)), 64), m.UI_GET_SYSNAME)
    else:
        print("  FAIL UI_GET_SYSNAME: linux/uinput.h is not shaped the way this row reads it")
        fails += 1

# _sysname() itself, over a stand-in fcntl.ioctl — no /dev/uinput: a kernel that refuses
# the request is the by-name fallback's only entry, and the reply is what the kernel wrote
# into the buffer, up to its NUL.
def sysname_under(ioctl):  # m._sysname() with fcntl.ioctl stood in by ioctl
    real, m.fcntl = m.fcntl, types.SimpleNamespace(ioctl=ioctl)
    try:
        return m._sysname(0)
    finally:
        m.fcntl = real

def refuses(fd, req, buf, mutate):  # a kernel without UI_GET_SYSNAME
    raise OSError(errno.ENOTTY, "Inappropriate ioctl for device")

def answers(fd, req, buf, mutate):  # one with it; fcntl.ioctl mutates the buffer it was
    if not mutate:                   # given, or hands the reply back as a copy
        return b"input57\0"
    buf[:8] = b"input57\0"

check("_sysname is empty where the kernel refuses the ioctl (the by-name fallback's only entry)",
      "", sysname_under(refuses))
check("_sysname is the kernel's reply up to its NUL", "input57", sysname_under(answers))

# What evdev_node() resolves a created device to, over a sysfs fixture of the harness's
# own — no /dev/uinput, nothing read about the host's input devices.
cls = os.path.join(sys.argv[2], "class", "input")
os.makedirs(cls, exist_ok=True)

def mkdev(name, dev, children):  # one sysfs input device: its name, its children, its
    d = os.path.join(cls, dev)   # eventNN class links (what /sys/class/input/eventN is)
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, "name"), "w", encoding="utf-8") as f:
        f.write(name)
    for c in children:
        os.makedirs(os.path.join(d, c), exist_ok=True)
        if c.startswith("event"):
            os.symlink(f"{dev}/{c}", os.path.join(cls, c))

# Two devices carrying one name: an older holder's and the one just created (a recycled,
# lower event number). Only the sysname tells them apart.
mkdev("Lumen Inject Mouse", "input21", ["event16"])
mkdev("Lumen Inject Mouse", "input57", ["event3", "mouse7"])
mkdev("AT Translated Set 2 keyboard", "input4", ["event5"])
# One whose name only extends the name looked up below, on the highest event node of all: a
# name scan that matched by prefix or substring would take it.
mkdev("Lumen Inject Mouse 2 Extra", "input70", ["event20"])

check("a sysname resolves to its own eventNN child, not the same-named device's",
      "/dev/input/event3", m.evdev_node("input57", "Lumen Inject Mouse", sysfs=cls))
check("without a sysname (no ioctl) the name scan takes the name's highest event node",
      "/dev/input/event16", m.evdev_node("", "Lumen Inject Mouse", sysfs=cls, timeout=0))
check("and the name is matched whole", "",
      m.evdev_node("", "Lumen Inject Mouse 2", sysfs=cls, timeout=0))
check("a sysname with no event child yet gives up at the timeout", "",
      m.evdev_node("input58", "Lumen Inject Mouse", sysfs=cls, timeout=0))

# The eventNN child can lag UI_DEV_CREATE: it is waited for, bounded.
os.makedirs(os.path.join(cls, "input58"), exist_ok=True)
late = threading.Timer(0.15, lambda: os.makedirs(os.path.join(cls, "input58", "event9")))
late.daemon = True
late.start()
check("a sysname whose event child appears later resolves to it", "/dev/input/event9",
      m.evdev_node("input58", "Lumen Inject Mouse", sysfs=cls))

sys.exit(1 if fails else 0)
PY
um=$?
(( um == 0 )) || fails=$((fails + 1))

echo
if (( fails == 0 )); then
  echo "smoke_harness: PASS"
  exit 0
fi
echo "smoke_harness: $fails failure(s)"
exit 1
