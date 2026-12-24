---
name: lumen-seat-lock-ppid-parse
description: "2026-12-24 notebook: scripts/seat-lock.sh's preflight read the parent pid with awk '{print $4}' on /proc/PID/stat, which mis-parses a comm containing a space (minimax-code ap) → 'S: unbound variable' under set -u → EVERY seat job on this host died before it started; the video bench's cpu_ticks had the same shape and mis-measured CPU."
summary: "seat-lock preflight died on every job: awk \$4 on /proc/PID/stat breaks on a comm with a space (minimax-code ap) → 'unbound variable'; ppid now parsed after the last ')'"
modules: scripts
topics: seat, broker, proc, bash, measurement
metadata:
  node_type: memory
  type: project
---

Verified 2026-12-24 on the **notebook** ([[lumen-notebook-hw]]): the seat broker's
preflight aborted on every invocation, and the video bench's CPU sampling mis-read
`/proc/PID/stat` for processes whose `comm` contains a space.

**The trap**
- `scripts/seat-lock.sh` walked the ancestor chain with `awk '{print $4}' "/proc/$walk/stat"`.
  `/proc/PID/stat` is `pid (comm) state ppid …`; `comm` may contain spaces and
  parentheses, so awk's `$4` is then a piece of the name, not the ppid. On this host the
  chain passes through `minimax-code ap` → the walk yielded `S` → `[[ "S" -gt 1 ]]` under
  `set -u` → **`S: unbound variable`**, the preflight died, and `seat-lock.sh with …`
  exited 1 *before* running the job. Symptom: a seat job that reports COULD-NOT-RUN on a
  seat that is actually free, with no capture anywhere.
- `scripts/video-compare/common.sh`'s `cpu_ticks` had the same shape
  (`awk '{print $14, $15}'`) → for a client whose name has a space, the bench's CPU%
  numbers were silently wrong (utime/stime shifted by one field).
- Both are fixed by reading the fields *after the last `") "`*: the ppid is the second
  field there, utime/stime the 12th and 13th. The fix is pure bash
  (`rest=${stat##*) }`), so the walk costs no subprocess.

**Why:** the symptom looks like a contaminated seat or a crashed smoke, and the defect is
invisible in `git diff`; only the shell's own error line shows it.

**How to apply:** never index `/proc/PID/stat` by awk field position — `comm` breaks it.
Strip the longest prefix ending in `") "` first, then take the fields. When a seat job
aborts before it starts, look for `unbound variable` in its output before assuming the
seat is dirty.

Rule proposal: add a shell-lint row that greps `scripts/` for `/proc/.*/stat` together
with `awk '{print $N'` — the pattern silently mis-measures, and it already bit two
scripts in one day.

Related: [[lumen-seatless-virtual-start]], [[lumen-video-bench-compare]],
[[lumen-video-software-decode-memory]].
