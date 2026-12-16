"""Artifacts of an E2E run: results.json, HTML gallery, video/GIF, summary table, run-to-run comparison."""
import html
import json
import shutil
import subprocess
import time
from collections.abc import Sequence
from pathlib import Path
from typing import Any

from .model import STATUSES, ScenarioResult


def srt_time(s: float) -> str:
    ms = int(s * 1000)
    return f"{ms // 3600000:02d}:{ms // 60000 % 60:02d}:{ms // 1000 % 60:02d},{ms % 1000:03d}"


def build_video(art: Path, results: Sequence[ScenarioResult]) -> tuple[Path | None, Path | None]:
    raw = art / "e2e-raw.mp4"
    if not raw.exists():
        return None, None
    srt = art / "e2e.srt"
    with srt.open("w") as f:
        for i, r in enumerate(results, 1):
            f.write(f"{i}\n{srt_time(max(0, r.t_start))} --> {srt_time(r.t_end)}\n{r.name}  [{r.status}]\n\n")
    mp4 = art / "e2e.mp4"
    style = "FontName=DejaVu Sans,FontSize=12,Bold=1,PrimaryColour=&H00FFFFFF,OutlineColour=&H80000000,BorderStyle=3,Alignment=1,MarginV=76,MarginL=8"
    r = subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-i", str(raw), "-vf",
                        f"subtitles={srt}:force_style='{style}'", "-c:v", "libx264", "-preset", "veryfast", "-crf", "24",
                        "-pix_fmt", "yuv420p", "-movflags", "+faststart", str(mp4)], capture_output=True)
    if r.returncode != 0 or not mp4.exists():
        shutil.copy(raw, mp4)
    # short GIF: whole run as a ~30 s timelapse, 640 px wide, 10 fps
    dur = 0.0
    p = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", str(mp4)],
                       capture_output=True, text=True)
    try:
        dur = float(p.stdout.strip())
    except ValueError:
        pass
    speed = max(1.0, dur / 30.0)
    gif = art / "e2e.gif"
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-i", str(mp4), "-vf",
                    f"setpts=PTS/{speed:.3f},fps=10,scale=640:-1:flags=lanczos,split[a][b];[a]palettegen=max_colors=96[p];"
                    f"[b][p]paletteuse=dither=bayer:bayer_scale=4", "-loop", "0", str(gif)], capture_output=True)
    try:
        raw.rename(art / "e2e-clean.mp4")     # un-subtitled capture, kept for re-processing
    except OSError:
        pass
    return (mp4 if mp4.exists() else None), (gif if gif.exists() else None)


def write_gallery(art: Path, results: Sequence[ScenarioResult], meta: dict[str, str], mp4: Path | None,
                  gif: Path | None) -> None:
    css = """body{font:14px system-ui,sans-serif;margin:24px;background:#16181d;color:#e6e6e6}
    table{border-collapse:collapse;width:100%}td,th{padding:6px 10px;border-bottom:1px solid #333;text-align:left;vertical-align:top}
    .PASS{color:#4ade80}.FLAKY{color:#facc15}.FAIL{color:#f87171}.ERROR{color:#fbbf24}.SKIP{color:#9ca3af}
    .card{background:#1f2229;border-radius:8px;padding:12px;margin:16px 0}
    .shots img{height:170px;margin:4px;border:1px solid #444;border-radius:4px}
    code,pre{background:#0d0f12;padding:2px 5px;border-radius:3px;white-space:pre-wrap}a{color:#7cc4ff}h1,h2{font-weight:600}"""
    n = counts(results)
    out = [f"<!doctype html><meta charset=utf-8><title>Xournal++ E2E</title><style>{css}</style>",
           f"<h1>Xournal++ interactive E2E</h1><p>{html.escape(meta['when'])} &middot; build <code>{html.escape(meta['build'])}</code>"
           f" &middot; renderer <code>{html.escape(meta['renderer'])}</code></p>",
           f"<p><b class=PASS>{n['PASS']} pass</b> &middot; <b class=FLAKY>{n['FLAKY']} flaky</b> &middot; <b class=FAIL>{n['FAIL']} fail</b> &middot; "
           f"<b class=ERROR>{n['ERROR']} error</b> &middot; <b class=SKIP>{n['SKIP']} skip</b></p>"]
    if mp4:
        out.append(f'<video src="{mp4.name}" controls width="960"></video>')
    if gif:
        out.append(f'<p><a href="{gif.name}">e2e.gif</a> &middot; <a href="{mp4.name if mp4 else "#"}">e2e.mp4</a> '
                   f'&middot; <a href="results.json">results.json</a></p>')
    out.append("<table><tr><th>Scenario</th><th>Group</th><th>Status</th><th>Checks</th><th>Time</th></tr>")
    for r in results:
        ok = sum(1 for c in r.checks if c["ok"])
        out.append(f"<tr><td><a href='#{html.escape(r.name)}'>{html.escape(r.name)}</a></td><td>{r.group}</td>"
                   f"<td class={r.status}>{r.status}</td><td>{ok}/{len(r.checks)}</td><td>{r.seconds:.1f}s</td></tr>")
    out.append("</table>")
    for r in results:
        out.append(f"<div class=card id='{html.escape(r.name)}'><h2>{html.escape(r.name)} <span class={r.status}>{r.status}</span></h2>")
        out.append("<ul>")
        for c in r.checks:
            out.append(f"<li class={'PASS' if c['ok'] else 'FAIL'}>{'PASS' if c['ok'] else 'FAIL'}: {html.escape(c['msg'])}"
                       + (f" <code>{html.escape(str(c['detail']))}</code>" if c["detail"] else "") + "</li>")
        out.append("</ul>")
        for note in r.notes:
            out.append(f"<p><i>note: {html.escape(note)}</i></p>")
        if r.error:
            out.append(f"<pre>{html.escape(r.error)}</pre>")
        out.append("<div class=shots>")
        for label, path in r.shots:
            out.append(f"<a href='{html.escape(path)}' title='{html.escape(label)}'><img loading=lazy src='{html.escape(path)}'></a>")
        out.append("</div></div>")
    (art / "index.html").write_text("\n".join(out))


def counts(results: Sequence[ScenarioResult]) -> dict[str, int]:
    return {k: sum(1 for r in results if r.status == k) for k in STATUSES}


def total_line(results: Sequence[ScenarioResult]) -> str:
    n = counts(results)
    return f"TOTAL {len(results)}: PASS={n['PASS']} FLAKY={n['FLAKY']} FAIL={n['FAIL']} ERROR={n['ERROR']} SKIP={n['SKIP']}"


def summary_table(results: Sequence[ScenarioResult]) -> str:
    w = max(len(r.name) for r in results) if results else 10
    lines = [f"{'SCENARIO'.ljust(w)}  GROUP   STATUS  CHECKS  TIME", "-" * (w + 34)]
    for r in results:
        ok = sum(1 for c in r.checks if c["ok"])
        lines.append(f"{r.name.ljust(w)}  {r.group.ljust(6)}  {r.status.ljust(6)}  {f'{ok}/{len(r.checks)}'.ljust(6)}  {r.seconds:5.1f}s")
    lines.append("-" * (w + 34))
    lines.append(total_line(results))
    return "\n".join(lines)


def compare(a: str | Path, b: str | Path) -> int:
    ra: dict[str, dict[str, Any]] = {r["name"]: r for r in json.loads(Path(a).read_text())["results"]}
    rb: dict[str, dict[str, Any]] = {r["name"]: r for r in json.loads(Path(b).read_text())["results"]}
    diffs = 0
    for name in sorted(set(ra) | set(rb)):
        sa, sb = ra.get(name, {}).get("status"), rb.get(name, {}).get("status")
        ca = [(c["msg"], c["ok"]) for c in ra.get(name, {}).get("checks", [])]
        cb = [(c["msg"], c["ok"]) for c in rb.get(name, {}).get("checks", [])]
        if sa != sb or ca != cb:
            diffs += 1
            print(f"DIFF {name}: {sa} -> {sb}")
            for x in set(ca) ^ set(cb):
                print("    ", x)
    print(f"stability: {len(ra)} vs {len(rb)} scenarios, {diffs} differing")
    return 1 if diffs else 0


def write_results(art: Path, results: Sequence[ScenarioResult], renderer: str | None, build: Path,
                  mp4: Path | None = None, gif: Path | None = None, extra: str = "") -> str:
    """results.json + gallery + summary.txt; returns the summary text."""
    meta = {"when": time.strftime("%Y-%m-%d %H:%M:%S"), "build": str(build), "renderer": renderer or "default"}
    (art / "results.json").write_text(json.dumps({"meta": meta, "results": [
        {"name": r.name, "group": r.group, "status": r.status, "seconds": round(r.seconds, 2), "checks": r.checks,
         "shots": r.shots, "error": r.error, "notes": r.notes} for r in results]}, indent=1))
    write_gallery(art, results, meta, mp4, gif)
    table = summary_table(results) + extra
    (art / "summary.txt").write_text(table + "\n")
    return table
