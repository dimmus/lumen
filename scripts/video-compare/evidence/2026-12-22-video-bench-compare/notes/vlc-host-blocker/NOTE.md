# VLC host blocker — vlc 3.0.24-7 cannot play any local file on this host

Recorded 2026-12-22, before the bench matrix, because it decides the vlc
cells' shape. Everything below was reproduced off-seat (dummy/null video
outputs only — no seat job) and is preserved in this directory.

## The failure

`vlc 3.0.24-7` (Arch, `pacman -Q`: vlc 3.0.24-7, ffmpeg 2:9.1-4, kernel
7.3.9-arch1-1) cannot play any local media file:

- The mp4 demuxer opens the file ("successfully opened", root box dump
  parses ftyp/mdat/moov correctly) and the input then EOFs immediately:
  `main input debug: EOF reached`, `Program doesn't contain anymore ES`,
  `dead input`. Reproduced on mp4 (ffmpeg-9-muxed 1080p probe clip AND a
  3 s 320x240 tiny.mp4), mkv, and webm — i.e. every container tried.
- The stream cache's pre-fill reports `pre-buffering done 0/296/1024 bytes`
  then the demux probes all "cannot peek". The amount varies run to run —
  the failure is timing/state dependent, not content dependent.
- Reproduced with `-I rc`, `-I rc --rc-fake-tty`, `-I rc --rc-unix <sock>`,
  and `-I dummy`; under `systemd-run --user` (outside this shell's process
  tree); with a pristine `HOME` (`env -i`); with and without the plugin
  cache (`--no-plugins-cache`); on tmpfs (/tmp) and ext4 (/var/tmp).

## The strace evidence

`vlc-strace.txt` / `vlc-s2.txt` (strace -f, openat/read/readv/pread64/lseek):

- VLC opens the media file once (`openat("/tmp/tiny.mp4", O_RDONLY|O_NONBLOCK|O_CLOEXEC) = 3`)
  and **never issues a single read/readv/pread64 on that fd** — the input
  pipeline reports "pre-buffering done 0 bytes" with no syscall touching the
  file. The stream layer stalls before its first read, then serves EOF.
- Reads of OTHER files work (lua scripts, plugins), the filesystem access
  module opens the fd fine, and my own reads of the same files (python
  os.read / os.readv / os.pread, dd, with and without O_NONBLOCK, at every
  offset) return full data — the files, the filesystem and the kernel
  syscall surface behave correctly for other processes.
- stdin playback (cat file | vlc -) prefills 296 bytes then stops — the
  same stall, source-independent.

## What it means for the bench

The vlc comparator cells cannot produce playback measurements on this host
tonight: no CPU% of a playing decode loop, no drop counters, no grabs. The
cells are run anyway (the card requires them), they record
`startup-failed` with the seat-side `-vv` log as evidence, and the run
report states the gap plainly instead of inventing numbers. The isolation
trigger (rc interface reading stdin breaks the input pipeline; -I dummy
gets as far as the demux open) is recorded for whoever fixes the host;
this is an environment/package regression, not Lumen behavior, and fixing
the host VLC is outside this task's write scope.
