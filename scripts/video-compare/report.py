#!/usr/bin/env python3
"""Aggregate the video bench evidence into the run report.

Reads every cell-*/{cell.json,cpu.csv,ssim.json} under the evidence dir and
writes RUN-REPORT.md next to them: the full comparison table (raw numbers,
every repeat, medians across repeats) and the speed-and-quality verdict, with
explicit statements wherever lumen-video loses to mpv gpu-next. A hand-written
RUN-REPORT.tail.md next to the report (the Quality/Findings/Verdict prose), if
present, is appended verbatim — the script never owns that text, so re-running
after fresh measurements cannot destroy it.
"""
import json
import statistics
import sys
from pathlib import Path

PLAYERS = ["lumen-video", "mpv-gpunext", "vlc", "mpv-dmabuf"]
PLAYER_LABEL = {
    "lumen-video": "lumen-video (libmpv/EGL subsurface)",
    "mpv-gpunext": "mpv --vo=gpu-next --gpu-context=wayland",
    "mpv-dmabuf": "mpv --vo=dmabuf-wayland",
    "vlc": "vlc 3.0.24 (wl_shm auto)",
}
CLIP_LABEL = {
    "h264": "H.264 1080p60 (hw-decodable)",
    "hevc": "HEVC 1080p30 (software decode)",
}


def median(v):
    return statistics.median(v) if v else None


def load_cell(cell_dir: Path) -> dict | None:
    cj = cell_dir / "cell.json"
    if not cj.is_file():
        return None
    cell = json.loads(cj.read_text())
    rows = []
    cpu_csv = cell_dir / "cpu.csv"
    if cpu_csv.is_file():
        lines = cpu_csv.read_text().strip().splitlines()[1:]
        for ln in lines:
            f = ln.split(",")
            if len(f) >= 9:
                try:
                    rows.append({
                        "t": float(f[0]), "cpu": float(f[1]),
                        "rssanon": float(f[2]), "pss": float(f[3]),
                        "comp_cpu": float(f[4]),
                        "drop_vo": float(f[5]) if f[5] else None,
                        "drop_dec": float(f[6]) if f[6] else None,
                        "fps": float(f[8]) if f[8] else None,
                    })
                except ValueError:
                    pass
    cell["samples"] = rows
    ssim_file = cell_dir / "ssim.json"
    cell["ssim"] = json.loads(ssim_file.read_text()) if ssim_file.is_file() else {}
    cell["dir"] = cell_dir.name
    return cell


def cell_stats(cell: dict) -> dict:
    """Per-repeat aggregates from the 60 s sampling window."""
    rows = cell["samples"]
    steady = [r for r in rows if r["t"] >= 5]  # skip the first 5 s inside the window
    out = {
        "n_samples": len(rows),
        "cpu_mean": statistics.fmean(r["cpu"] for r in steady) if steady else None,
        "cpu_p90": (lambda v: sorted(v)[int(0.9 * len(v))])([r["cpu"] for r in steady]) if steady else None,
        "rssanon_med": median([r["rssanon"] for r in steady]) if steady else None,
        "pss_med": median([r["pss"] for r in steady]) if steady else None,
        "comp_cpu_mean": statistics.fmean(r["comp_cpu"] for r in steady) if steady else None,
    }
    drops = [(r["drop_vo"], r["drop_dec"]) for r in rows
             if r["drop_vo"] is not None and r["drop_dec"] is not None]
    if drops:
        out["drop_vo_last"] = drops[-1][0]
        out["drop_dec_last"] = drops[-1][1]
        if len(drops) >= 2 and rows[-1]["t"] > rows[0]["t"]:
            span = rows[-1]["t"] - rows[0]["t"]
            out["drop_rate_ps"] = (drops[-1][0] - drops[0][0]) / span
    fps_vals = [r["fps"] for r in rows if r["fps"] is not None and r["fps"] > 0]
    out["fps_med"] = median(fps_vals)
    gw = cell.get("ssim", {}).get("grabs", {}).get("window")
    gf = cell.get("ssim", {}).get("grabs", {}).get("full")
    out["ssim_window"] = gw.get("ssim") if isinstance(gw, dict) else None
    out["ssim_full"] = gf.get("ssim") if isinstance(gf, dict) else None
    return out


def fmt(v, nd=2, suffix=""):
    if v is None:
        return "n/a"
    return f"{v:.{nd}f}{suffix}"


def main(evid_dir: str) -> int:
    evid = Path(evid_dir)
    cells = [load_cell(d) for d in sorted(evid.glob("cell-*"))]
    cells = [c for c in cells if c]

    groups: dict[tuple[str, str], list[dict]] = {}
    for c in cells:
        groups.setdefault((c["player"], c["clip"]), []).append(c)
    # canonical order first, then anything unexpected (so no cell can be dropped)
    players_order = [p for p in PLAYERS if any(c["player"] == p for c in cells)]
    players_order += [p for p in dict.fromkeys(c["player"] for c in cells)
                      if p not in players_order]

    lines = []
    A = lines.append
    A("# Video bench: lumen-video vs mpv (gpu-next, dmabuf-wayland) vs vlc")
    A("")
    A(f"Evidence: `{evid}` — one brokered bench ticket per cell, the acquired line")
    A("is in every `cell-*/run.log` (the report quotes them verbatim below).")
    A("Host: notebook `iritur` (i915 HD 5500 + nouveau; drivers below), the LIVE")
    A("session's installed lumen-compositor as the display server, eDP-1")
    A("3200x1800@2x (logical 1600x900), vulkan composite.")
    A("")
    A("## Method")
    A("")
    A("- Cells: 4 players x 2 clips x >=3 repeats, interleaved rep-major; each")
    A("  cell launches the player as an ordinary client, settles 6 s, samples")
    A("  60 s at 1 Hz, fullscreens while still PLAYING and grabs, restores")
    A("  windowed, pauses, grabs again, quits.")
    A("- CPU%: /proc/<pid>/stat utime+stime deltas over the window (steady-state")
    A("  = mean of samples 5..60 s; per-repeat values in the table, median across")
    A("  repeats is the headline).")
    A("- Memory: RssAnon from /proc/<pid>/status and Pss from")
    A("  /proc/<pid>/smaps_rollup ONLY (this kernel: status has RssAnon but no")
    A("  Pss; smaps_rollup has Pss but no RssAnon — measured, the card's premise).")
    A("  Reported per repeat as the in-window median of each.")
    A("- Dropped frames: mpv via input-ipc-server drop-frame-count +")
    A("  decoder-frame-drop-count; lumen-video via its 1 Hz lx.trace stats lines")
    A("  (drop=<vo>+<decoder>); vlc via its verbose log (see its cell note).")
    A("  Values are the cumulative counters at the end of the sampling window")
    A("  (players start at zero).")
    A("- Quality: two grabs per cell, both vs the ffmpeg REFERENCE (the source")
    A("  frame at the grab's position, lanczos-scaled to the same size, ffmpeg")
    A("  ssim filter). WINDOWED: player paused first, grab vs the exact frozen")
    A("  position, scored over a +/-0.25 s frame window (mpv gets one explicit")
    A("  frame-step so its paused commit is deterministic). FULLSCREEN: grabbed")
    A("  while PLAYING — the paused-to-fullscreen transition blanks the surface")
    A("  on this compositor for both clients (measured, see the grab-protocol")
    A("  note) — with the position estimated from the player's sample advanced")
    A("  by elapsed wall time, scored by a two-stage search (coarse every 4th")
    A("  frame over +/-1.2 s, then +/-5 frames). Offsets are recorded per grab;")
    A("  windowed offsets sit at ~0 for mpv, which calibrates the method.")
    A("- Windowed sizes: mpv --autofit=1600x900 (800x450 logical, 1600x900")
    A("  physical buffer at scale 2) and VLC --width 1600 --height 900 (scale-1")
    A("  buffer, same physical size) — a real downscale of the 1920x1080 source;")
    A("  lumen-video keeps its default centered 960x540 logical (1920x1080")
    A("  physical buffer = native res; its window size is not settable and the")
    A("  snap actions tile the window into the shell panel's click zone —")
    A("  measured, see the cell logs). The scorer scales each reference to the")
    A("  player's own grab (largest centered 16:9 area, lumen-video's control")
    A("  bar cropped off), so each SSIM is per-player against its own ideal;")
    A("  the fullscreen grabs (3200x1800 for everyone) are the uniform case.")
    A("")
    A("## The comparison table")
    A("")
    A("| player | clip | rep | verdict | exit | CPU% (mean/p90) | RssAnon kB | Pss kB | comp CPU% | drops vo+dec | fps | SSIM win | SSIM full |")
    A("|---|---|---|---|---|---|---|---|---|---|---|---|---|")
    for (player, clip) in [(p, c) for p in players_order for c in ("h264", "hevc")]:
        cs = groups.get((player, clip), [])
        for cell in sorted(cs, key=lambda c: c["rep"]):
            st = cell_stats(cell)
            verdict = cell.get("verdict", "?")
            hw = cell.get("hwdec_seen", "")
            A(f"| {PLAYER_LABEL.get(player, player)} | {CLIP_LABEL.get(clip, clip)} | {cell['rep']} "
              f"| {verdict}{' — ' + hw if hw else ''} "
              f"| {fmt(cell.get('exit_code'), 0)} "
              f"| {fmt(st['cpu_mean'])}/{fmt(st['cpu_p90'])} "
              f"| {fmt(st['rssanon_med'], 0)} | {fmt(st['pss_med'], 0)} "
              f"| {fmt(st['comp_cpu_mean'])} "
              f"| {fmt(st.get('drop_vo_last'), 0)}+{fmt(st.get('drop_dec_last'), 0)} "
              f"({fmt(st.get('drop_rate_ps'), 1)}/s) "
              f"| {fmt(st.get('fps_med'), 1)} "
              f"| {fmt(st.get('ssim_window'), 4)} | {fmt(st.get('ssim_full'), 4)} |")
        if cs:
            stats = [cell_stats(c) for c in sorted(cs, key=lambda c: c["rep"])]
            med = lambda k: median([s[k] for s in stats if s.get(k) is not None])  # noqa: E731
            A(f"| **median ({len(cs)} reps)** | {CLIP_LABEL.get(clip, clip)} | — | — | — "
              f"| {fmt(med('cpu_mean'))}/{fmt(med('cpu_p90'))} "
              f"| {fmt(med('rssanon_med'), 0)} | {fmt(med('pss_med'), 0)} "
              f"| {fmt(med('comp_cpu_mean'))} "
              f"| {fmt(med('drop_vo_last'), 0)}+{fmt(med('drop_dec_last'), 0)} "
              f"| {fmt(med('fps_med'), 1)} "
              f"| {fmt(med('ssim_window'), 4)} | {fmt(med('ssim_full'), 4)} |")
    A("")
    A("## Per-cell evidence index")
    A("")
    for c in sorted(cells, key=lambda c: c["dir"]):
        st = cell_stats(c)
        ticket = ""
        runlog = evid / c["dir"] / "run.log"
        if runlog.is_file():
            for ln in runlog.read_text().splitlines():
                if "seat-lock: acquired" in ln:
                    ticket = ln.strip()
                    break
        A(f"- `{c['dir']}`: {c['player']} × {c['clip']} × rep{c['rep']} — "
          f"{c.get('verdict')}, exit={c.get('exit_code')}, "
          f"pos={c.get('frozen_pos_s')}, hwdec={c.get('hwdec_seen') or 'n/a'}; "
          f"{ticket or 'NO TICKET LINE'}")
    A("")

    # ── mechanical rankings (computed, no judgment): per clip, the medians ──
    A("## Computed rankings per clip (medians across repeats)")
    A("")
    for clip in ("h264", "hevc"):
        A(f"### {CLIP_LABEL.get(clip, clip)}")
        A("")
        A("| player | CPU% med | RssAnon kB med | Pss kB med | drops vo+dec med | SSIM window med | SSIM full med |")
        A("|---|---|---|---|---|---|---|")
        rank = {}
        for player in players_order:
            cs = groups.get((player, clip), [])
            if not cs:
                continue
            stats = [cell_stats(c) for c in cs]
            med = lambda k: median([s[k] for s in stats if s.get(k) is not None])  # noqa: E731
            cpu, rss, pss = med("cpu_mean"), med("rssanon_med"), med("pss_med")
            dv, dd, sw, sf = (med("drop_vo_last"), med("drop_dec_last"),
                              med("ssim_window"), med("ssim_full"))
            rank[player] = (cpu, rss, pss, sw, sf)
            A(f"| {PLAYER_LABEL.get(player, player)} | {fmt(cpu)} | {fmt(rss, 0)} | {fmt(pss, 0)} "
              f"| {fmt(dv, 0)}+{fmt(dd, 0)} | {fmt(sw, 4)} | {fmt(sf, 4)} |")
        runnable = {p: v for p, v in rank.items() if v[0] is not None}
        if "lumen-video" in runnable and "mpv-gpunext" in runnable:
            lu, mn = runnable["lumen-video"], runnable["mpv-gpunext"]
            A("")
            A(f"- CPU: lumen-video {fmt(lu[0])}% vs mpv gpu-next {fmt(mn[0])}% — "
              + ("lumen-video LOWER (wins)" if lu[0] < mn[0] else
                 "lumen-video HIGHER — lumen-video loses to mpv gpu-next on CPU" if lu[0] > mn[0]
                 else "tie"))
            A(f"- RssAnon: lumen-video {fmt(lu[1], 0)} kB vs mpv gpu-next {fmt(mn[1], 0)} kB — "
              + ("lumen-video LOWER (wins)" if (lu[1] or 0) < (mn[1] or 0) else
                 "lumen-video HIGHER — loses on memory" if (lu[1] or 0) > (mn[1] or 0) else "tie"))
            # no SSIM on either side is "unmeasured", never a tie — a tie
            # would claim the comparison was run and came out equal
            if lu[3] is None or mn[3] is None:
                ssim_v = "unmeasured — not comparable"
            else:
                ssim_v = ("lumen-video HIGHER (wins)" if lu[3] > mn[3] else
                          "lumen-video LOWER — loses on quality" if lu[3] < mn[3]
                          else "tie")
            A(f"- SSIM (window): lumen-video {fmt(lu[3], 4)} vs mpv gpu-next {fmt(mn[3], 4)} — {ssim_v}")
        A("")
    A("## Verdict")
    A("")
    A("(written from the tables above after the run — see the report text that")
    A("follows this line)")
    report = "\n".join(lines) + "\n"
    tail = evid / "RUN-REPORT.tail.md"  # hand-written prose, appended verbatim
    if tail.is_file():
        report += tail.read_text()
    (evid / "RUN-REPORT.md").write_text(report)
    print(f"report written: {evid / 'RUN-REPORT.md'}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1] if len(sys.argv) > 1 else "."))
