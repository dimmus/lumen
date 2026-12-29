#!/usr/bin/env python3
"""Off-seat SSIM scoring for the video bench grabs.

For every cell directory (cell-<player>-<clip>-<rep>) that carries a grab and
a frozen position, compare the grabbed pixels against the ffmpeg REFERENCE:
the source frame at the player's paused position, scaled to the grab's crop
size with lanczos (ffmpeg's high-quality chain — the reference the card names).

Because the frozen position is only known to the players' own report precision
(lumen-video prints one stats line per second with 0.1 s resolution; mpv/vlc
report exact positions), each grab is scored against a window of candidate
frames around the reported position and the BEST is kept, with its offset
recorded. mpv's exact-position cells double as the calibration of what the
alignment window costs: their best offset should sit at ~0.

Usage: score_ssim.py EVID_DIR
Writes ssim.json into each scored cell and prints a summary table.
"""
import json
import math
import subprocess
import sys
from pathlib import Path

ALIGN_WINDOW_S = 0.25   # windowed grabs: paused, exact player-reported position
FS_ALIGN_WINDOW_S = 1.2  # fullscreen grabs: playing estimate, wider search
CLIPS = {
    "h264": "/var/tmp/lumen-video-probe/probe-h264-1080p60.mp4",
    "hevc": "/var/tmp/lumen-video-probe/probe-hevc-1080p.mp4",
}


def ffprobe_fps(path: str) -> float:
    out = subprocess.run(
        ["ffprobe", "-v", "error", "-select_streams", "v:0",
         "-show_entries", "stream=avg_frame_rate", "-of", "csv=p=0", path],
        check=True, capture_output=True, text=True).stdout.strip()
    num, _, den = out.partition("/")
    return float(num) / float(den or 1)


def crop_rect(cell: dict, grab_kind: str, grab_size: tuple[int, int]) -> tuple[int, int, int, int]:
    """The pixels of the grab that show the player's window (physical px).

    lumen-video's lx.ui control bar overlays the video's bottom edge and is
    part of every lumen-video grab — it is the app's chrome, not its video
    path, so 64 physical px (32 logical) are cropped off the bottom of
    lumen-video grabs before scoring. mpv (--osc=no) and VLC have no chrome
    in the grab.
    """
    scale = cell.get("scale") or 1
    win = cell.get("window") or {}
    w, h = grab_size
    if grab_kind == "full":
        cw, ch = w, h
        x = y = 0
    else:
        x = int(round((win.get("x") or 0) * scale))
        y = int(round((win.get("y") or 0) * scale))
        cw = int(round((win.get("w") or 0) * scale))
        ch = int(round((win.get("h") or 0) * scale))
        cw = min(cw, w - x)
        ch = min(ch, h - y)
    if cell.get("player") == "lumen-video":
        ch = max(ch - 64, 0)
    # the video is 16:9: score only the largest centered 16:9 area of the
    # remaining rect, whichever axis is the binding one (a no-op when the crop
    # is already 16:9). Without this the reference would be aspect-distorted
    # wherever the chrome crop unbalanced the rect.
    if cw > 0 and ch > 0:
        if cw / ch > 16 / 9:      # too wide -> shrink width
            new_cw = int(round(ch * 16 / 9))
            x += (cw - new_cw) // 2
            cw = new_cw
        elif ch / cw > 9 / 16:    # too tall -> shrink height
            new_ch = int(round(cw * 9 / 16))
            y += (ch - new_ch) // 2
            ch = new_ch
    return x, y, max(cw, 0), max(ch, 0)


def png_size(path: Path) -> tuple[int, int]:
    out = subprocess.run(
        ["ffprobe", "-v", "error", "-show_entries",
         "stream=width,height", "-of", "csv=p=0", str(path)],
        check=True, capture_output=True, text=True).stdout.strip()
    w, _, h = out.partition(",")
    return int(w), int(h)


def ssim_one(grab_crop: Path, ref_png: Path) -> float:
    """Mean SSIM (ffmpeg ssim filter, All) between the crop and the reference."""
    proc = subprocess.run(
        ["ffmpeg", "-hide_banner", "-nostats", "-i", str(grab_crop),
         "-i", str(ref_png), "-filter_complex", "ssim", "-f", "null", "-"],
        capture_output=True, text=True)
    if proc.returncode != 0:
        raise RuntimeError(f"ssim filter failed: {proc.stderr[-200:]}")
    for line in proc.stderr.splitlines():
        if "All:" in line:
            return float(line.split("All:")[1].split("(")[0])
    raise RuntimeError(f"no SSIM line: {proc.stderr[-200:]}")


def reference_frame(clip: str, t: float, cw: int, ch: int, out_png: Path) -> None:
    # The YUV->RGB conversion is calibrated once on mpv-gpunext-h264-1 (a
    # four-variant test — {bt601,bt709}x{tv,pc} — peaked at in_range=tv +
    # bt601; both players are mpv internally and share the conversion, so the
    # calibration is common to the whole comparison; the absolute SSIM stays
    # depressed by any residual mismatch and is read comparatively).
    subprocess.run(
        ["ffmpeg", "-hide_banner", "-loglevel", "error", "-y",
         "-ss", f"{t:.4f}", "-i", clip, "-frames:v", "1",
         "-vf", f"scale=in_range=tv:in_color_matrix=bt601,"
                f"scale={cw}:{ch}:flags=lanczos",
         str(out_png)],
        check=True, capture_output=True)


def score_grab(cell_dir: Path, clip: str, fps: float, grab_name: str,
               pos: float, align_window: float) -> dict:
    grab = cell_dir / grab_name
    gw, gh = png_size(grab)
    kind = "window" if "window" in grab_name else "full"
    x, y, cw, ch = crop_rect(json.loads((cell_dir / "cell.json").read_text()),
                             kind, (gw, gh))
    if cw <= 0 or ch <= 0:
        raise RuntimeError(f"empty crop rect for {grab_name}: {x},{y} {cw}x{ch}")
    crop = cell_dir / f".crop-{grab_name}.png"
    subprocess.run(
        ["ffmpeg", "-hide_banner", "-loglevel", "error", "-y",
         "-i", str(grab), "-vf", f"crop={cw}:{ch}:{x}:{y}", str(crop)],
        check=True, capture_output=True)
    tmp = cell_dir / f".ref-{grab_name}.png"
    step = 1.0 / fps
    # window grabs: exhaustive over the alignment window (exact paused
    # positions). fullscreen grabs (kept for cells that carry one): two-stage —
    # coarse every-4th-frame over the wide playing-estimate window, then
    # fine ±5 frames around the coarse best.
    if kind == "window":
        offsets = [i * step for i in range(-max(1, int(align_window * fps)),
                                           max(1, int(align_window * fps)) + 1)]
    else:
        coarse = [i * 4 * step
                  for i in range(-int(align_window * fps / 4),
                                 int(align_window * fps / 4) + 1)]
        stage1 = {"ssim": -1.0, "offset_s": 0.0, "n_candidates": 0}
        for off in coarse:
            if pos + off < 0:
                continue
            reference_frame(clip, pos + off, cw, ch, tmp)
            s = ssim_one(crop, tmp)
            stage1["n_candidates"] += 1
            if s > stage1["ssim"]:
                stage1["ssim"], stage1["offset_s"] = s, off
        offsets = [stage1["offset_s"] + i * step for i in range(-5, 6)]
    best = {"ssim": -1.0, "offset_s": None, "n_candidates": 0}
    for off in offsets:
        t = pos + off
        if t < 0:
            continue
        reference_frame(clip, t, cw, ch, tmp)
        s = ssim_one(crop, tmp)
        best["n_candidates"] += 1
        if s > best["ssim"]:
            best = {"ssim": round(s, 5), "offset_s": round(off, 4),
                    "n_candidates": best["n_candidates"]}
    tmp.unlink(missing_ok=True)
    crop.unlink(missing_ok=True)
    return best


def main(evid_dir: str) -> int:
    evid = Path(evid_dir)
    if not evid.is_dir():
        print(f"no evidence dir {evid}", file=sys.stderr)
        return 2
    fps_cache = {}
    for cell_dir in sorted(evid.glob("cell-*")):
        cell_file = cell_dir / "cell.json"
        if not cell_file.is_file():
            continue
        cell = json.loads(cell_file.read_text())
        clip = CLIPS[cell["clip"]]
        if clip not in fps_cache:
            fps_cache[clip] = ffprobe_fps(clip)
        fps = fps_cache[clip]
        result = {"clip_fps": fps, "grabs": {}}
        pos_win = cell.get("frozen_pos_s")
        pos_full = cell.get("fs_pos_s")
        has_win = (cell_dir / "grab-window.png").is_file()
        has_full = (cell_dir / "grab-full.png").is_file()
        if (pos_win is None and pos_full is None) or not (has_win or has_full):
            result["note"] = "no grab or no position (player did not render)"
            (cell_dir / "ssim.json").write_text(json.dumps(result, indent=1))
            print(f"{cell_dir.name}: skipped ({result['note']})")
            continue
        for grab_name, pos in (("grab-window.png", pos_win),
                               ("grab-full.png", pos_full)):
            if not (cell_dir / grab_name).is_file():
                continue
            kind = "window" if "window" in grab_name else "full"
            if pos is None:
                result["grabs"][kind] = {"error": "no position recorded for grab"}
                print(f"{cell_dir.name} {kind}: skipped (no position)")
                continue
            try:
                align = ALIGN_WINDOW_S if kind == "window" else FS_ALIGN_WINDOW_S
                result["grabs"][kind] = score_grab(cell_dir, clip, fps, grab_name,
                                                   pos, align)
                g = result["grabs"][kind]
                print(f"{cell_dir.name} {kind}: ssim={g['ssim']} "
                      f"offset={g['offset_s']}s over {g['n_candidates']} candidates")
            except Exception as e:  # noqa: BLE001 — record and keep scoring
                result["grabs"][kind] = {"error": str(e)}
                print(f"{cell_dir.name} {kind}: ERROR {e}")
        (cell_dir / "ssim.json").write_text(json.dumps(result, indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1] if len(sys.argv) > 1 else "."))
