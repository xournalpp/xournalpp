"""Command line of the E2E suite: tool checks, helper build, scheduling, reporting."""
import argparse
import os
import re
import shutil
import subprocess
import sys
import time
from collections.abc import Sequence
from dataclasses import dataclass
from pathlib import Path

import psutil

from . import policy, report
from .model import ResultDict, as_result
from .sched import Job, SchedConfig, Scheduler
from .ui import make_ui
from .worker import Scenario, load_scenarios

TOOLS = ["cage", "grim", "ffmpeg", "gdbus", "dbus-daemon", "wayland-scanner", "cc", "pkg-config"]


@dataclass
class Args:
    build_dir: str | None
    filter: str
    src_dir: str | None
    inject: str | None
    out: str | None
    no_video: bool
    fps: int
    renderer: str | None
    allow_fail: bool
    list_only: bool
    compare: list[str] | None
    jobs: int | None
    max_jobs: int
    no_adaptive: bool
    no_retry: bool
    fail_on_flaky: bool
    scenario_timeout: float
    plain: bool
    selftest: bool
    simulate_scaler: str | None
    names_file: str | None


def parse_args(argv: Sequence[str]) -> Args:
    ap = argparse.ArgumentParser(prog="e2e.py", description="Xournal++ interactive end-to-end suite")
    ap.add_argument("build_dir", nargs="?", help="build directory containing the xournalpp binary")
    ap.add_argument("filter", nargs="?", default="", help="regex or substring on scenario name / group")
    ap.add_argument("--build-dir", dest="build_dir_opt", help=argparse.SUPPRESS)
    ap.add_argument("--filter", dest="filter_opt", default=None, help=argparse.SUPPRESS)
    ap.add_argument("--src-dir", help="source tree (default: derived from this script)")
    ap.add_argument("--inject", default=None, help="path of the xopp-inject helper (default: build it)")
    ap.add_argument("--out", default=None, help="artifact dir (default <build>/e2e-artifacts)")
    ap.add_argument("--no-video", action="store_true")
    ap.add_argument("--fps", type=int, default=20)
    ap.add_argument("--renderer", default=os.environ.get("XOPP_E2E_GSK_RENDERER"),
                    help="force GSK_RENDERER for the app (ngl|gl|vulkan|cairo); default: GTK's choice")
    ap.add_argument("--allow-fail", action="store_true", help="exit 0 even if scenarios FAIL (ERRORs still fail)")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--compare", nargs=2, metavar=("A.json", "B.json"))
    ap.add_argument("-j", "--jobs", type=int, default=None,
                    help="parallel sessions (default: XOPP_E2E_JOBS or sized from cores/RAM/load); the video needs 1")
    ap.add_argument("--max-jobs", type=int, default=8, help="upper bound for the automatic session count (default 8)")
    ap.add_argument("--no-adaptive", action="store_true", help="never scale the session count down under pressure")
    ap.add_argument("--no-retry", action="store_true",
                    help="parallel runs: do not re-run failed scenarios alone to tell load flakes from failures")
    ap.add_argument("--fail-on-flaky", action="store_true",
                    help="exit non-zero if a scenario failed in the parallel run and only passed on the solo retry (FLAKY)")
    ap.add_argument("--scenario-timeout", type=float, default=600.0, help="kill a session stuck on one scenario (s)")
    ap.add_argument("--plain", action="store_true", help="plain line output even on a terminal")
    ap.add_argument("--selftest", action="store_true", help="check the scheduling policy (no display needed)")
    ap.add_argument("--simulate-scaler", metavar="TRACE", nargs="?", const="all",
                    help="print scaler decisions for a synthetic pressure trace (ram|load|calm|all); starts nothing")
    ap.add_argument("--names-file", default=None, help=argparse.SUPPRESS)  # exact scenario list
    ns = ap.parse_args(list(argv))
    flt: str = ns.filter_opt if ns.filter_opt is not None else ns.filter
    return Args(build_dir=ns.build_dir_opt or ns.build_dir, filter=flt, src_dir=ns.src_dir, inject=ns.inject,
                out=ns.out, no_video=ns.no_video, fps=ns.fps, renderer=ns.renderer, allow_fail=ns.allow_fail,
                list_only=ns.list, compare=ns.compare, jobs=ns.jobs, max_jobs=ns.max_jobs, no_adaptive=ns.no_adaptive,
                no_retry=ns.no_retry, fail_on_flaky=ns.fail_on_flaky, scenario_timeout=ns.scenario_timeout,
                plain=ns.plain, selftest=ns.selftest, simulate_scaler=ns.simulate_scaler, names_file=ns.names_file)


def check_tools() -> None:
    for tool in TOOLS:
        if not shutil.which(tool):
            print(f"e2e: missing tool '{tool}'", file=sys.stderr)
            sys.exit(77)


def build_helper(src: Path, build: Path) -> str:
    """Compile xopp-inject (one C file + two scanner-generated protocol stubs) unless it is up to date."""
    out = Path(os.environ.get("E2E_HELPER_DIR") or build / "e2e")
    gen = out / "gen"
    gen.mkdir(parents=True, exist_ok=True)
    exe = out / "xopp-inject"
    csrc = src / "test/e2e/xopp-inject.c"
    proto = src / "test/e2e/protocols"
    if exe.exists() and os.access(exe, os.X_OK) and csrc.stat().st_mtime <= exe.stat().st_mtime:
        return str(exe)
    for x in ("virtual-keyboard-unstable-v1", "wlr-virtual-pointer-unstable-v1"):
        subprocess.run(["wayland-scanner", "client-header", str(proto / f"{x}.xml"), str(gen / f"{x}-client-protocol.h")],
                       check=True)
        subprocess.run(["wayland-scanner", "private-code", str(proto / f"{x}.xml"), str(gen / f"{x}-protocol.c")],
                       check=True)
    flags = subprocess.run(["pkg-config", "--cflags", "--libs", "wayland-client", "xkbcommon"], check=True,
                           capture_output=True, text=True).stdout.split()
    subprocess.run(["cc", "-O1", "-Wall", "-Wextra", "-Wno-unused-parameter", f"-I{gen}", str(csrc),
                    *sorted(str(p) for p in gen.glob("*-protocol.c")), "-o", str(exe), *flags], check=True)
    return str(exe)


def select(scenarios: Sequence[Scenario], a: Args) -> list[Scenario]:
    sel = [s for s in scenarios if not a.filter or re.search(a.filter, s[0]) or re.search(a.filter, s[1])]
    if a.names_file:
        wanted = set(Path(a.names_file).read_text().split())
        sel = [s for s in sel if s[0] in wanted]
    return sel


def plan_jobs(a: Args, n: int, footprint: int, load_aware: bool = True) -> tuple[int, str]:
    """-> (sessions, reason). `load_aware=False` gives the machine's capacity (the adaptive scaler's cap)."""
    env = os.environ.get("XOPP_E2E_JOBS")
    explicit = a.jobs if a.jobs is not None else (int(env) if env else None)
    if explicit is not None:
        return max(1, min(explicit, n)), "requested"
    return policy.default_jobs(psutil.cpu_count() or 2, psutil.cpu_count(logical=False),
                               int(psutil.virtual_memory().available), os.getloadavg()[0], footprint, n, a.max_jobs,
                               load_aware)


def main(argv: Sequence[str], entry: Path, here: Path) -> None:
    """`entry` is scripts/e2e/e2e.py (re-executed with --worker for the session workers); `here` is test/e2e."""
    a = parse_args(argv)
    if a.compare:
        sys.exit(report.compare(a.compare[0], a.compare[1]))
    if a.selftest:
        from .selftest import run
        sys.exit(run())
    if a.simulate_scaler:
        from .selftest import simulate
        sys.exit(simulate(a.simulate_scaler))
    if a.list_only and a.build_dir and not a.filter and not Path(a.build_dir).is_dir():
        a.build_dir, a.filter = None, a.build_dir      # `--list <filter>` without a build dir
    if not a.list_only and not a.build_dir:
        print("usage: e2e.py <build-dir> [scenario-filter] [options]", file=sys.stderr)
        sys.exit(2)

    sel = select(load_scenarios(here), a)
    if a.list_only:
        for n, g, _ in sel:
            print(f"{g:6} {n}")
        return
    if not sel:
        print("no scenario matches", a.filter)
        sys.exit(2)
    assert a.build_dir is not None

    src = Path(a.src_dir).resolve() if a.src_dir else here.parent.parent
    build = Path(a.build_dir).resolve()
    check_tools()
    if not (build / "xournalpp").exists() or not os.access(build / "xournalpp", os.X_OK):
        print(f"e2e: {build}/xournalpp not built (run ninja first)", file=sys.stderr)
        sys.exit(2)
    inject = a.inject or build_helper(src, build)

    art = Path(a.out).resolve() if a.out else build / "e2e-artifacts"
    stored = policy.load_timings(art)
    if art.exists():
        shutil.rmtree(art)
    art.mkdir(parents=True)
    if stored:
        policy.save_timings(art, stored)     # survives the artifact wipe; refreshed at the end of the run

    ui = make_ui(a.plain)
    jobs_n, why = plan_jobs(a, len(sel), policy.INITIAL_FOOTPRINT)                       # where the run starts
    cap_n, _ = plan_jobs(a, len(sel), policy.INITIAL_FOOTPRINT, load_aware=False)        # what the machine can take
    cap_n = max(cap_n, jobs_n)
    video = not a.no_video and cap_n == 1
    if not a.no_video and cap_n > 1:
        ui.info("parallel run: no video (use --jobs 1 for the recording)")

    names = [n for n, _, _ in sel]
    groups = {n: g for n, g, _ in sel}
    est = policy.estimates(names, policy.ema_of(stored))
    job_list = [Job(n, groups[n], est[n]) for n in policy.order_longest_first(names, est)]

    def worker_cmd(label: str, idx: int) -> list[str]:
        cmd = [sys.executable, "-B", str(entry), "--worker", "--build-dir", str(build), "--out", str(art),
               "--log-root", str(art / "sessions" / f"{label}w{idx}"), "--fps", str(a.fps), "--inject", inject]
        if a.renderer:
            cmd += ["--renderer", a.renderer]
        if video:
            cmd.append("--video")
        return cmd

    cfg = SchedConfig(worker_cmd=worker_cmd, art=art, scenario_timeout=a.scenario_timeout)
    adaptive = not a.no_adaptive and cap_n > 1
    known = sum(1 for n in names if n in stored)
    start_note = f", starting with {jobs_n} because of the current load" if jobs_n < cap_n else ""
    ui.info(f"{len(names)} scenarios in up to {cap_n} parallel session(s){start_note} ({why}); "
            f"{known} with known timings{'' if adaptive else ', adaptive scaling off'}")

    ui.start()
    t0 = time.monotonic()
    sched = Scheduler(cfg, ui)
    try:
        main_res = sched.run(job_list, cap_n, adaptive, jobs_n)
    finally:
        ui.stop()
    wall = time.monotonic() - t0
    durations = {n: r["seconds"] for n, r in main_res.items() if r["status"] != "ERROR" and r["seconds"] > 0}

    results: dict[str, ResultDict] = {n: main_res[n] for n in names}
    extra = ""
    failed = [n for n in names if results[n]["status"] in ("FAIL", "ERROR")]
    if failed and not a.no_retry and cap_n > 1:
        ui.info(f"re-running {len(failed)} failed scenario(s) alone")
        ui.start()
        try:
            retry = Scheduler(cfg, ui, label="retry-").run([Job(n, groups[n], est[n]) for n in failed], 1, False)
        finally:
            ui.stop()
        flaky: list[str] = []
        for n in failed:
            again = retry[n]
            if again["status"] == "PASS":
                again = again.copy()
                again["status"] = "FLAKY"      # visible in the summary/gallery, fatal only with --fail-on-flaky
                again["notes"] = [*again["notes"], "failed in the parallel run, passed alone"]
                flaky.append(n)
            results[n] = again
        if flaky:
            extra = "\nFLAKY (failed in the parallel run, passed alone): " + ", ".join(flaky)
            if a.fail_on_flaky:
                extra += "\n--fail-on-flaky: flaky scenarios count as failures"
    scaled = f", scaled down to {sched.min_target}" if sched.min_target < cap_n else ""
    extra += f"\nwall time {wall:.0f}s with {cap_n} sessions{scaled}"

    final = [as_result(results[n]) for n in names]
    mp4 = gif = None
    if video:
        mp4, gif = report.build_video(art, final)
    text = report.write_results(art, final, a.renderer, build, mp4, gif, extra)
    policy.save_timings(art, policy.update_timings(stored, durations))
    ui.summary(final, text, extra)
    print(f"\nartifacts: {art}\n  gallery: {art / 'index.html'}\n  video:   {mp4}\n  gif:     {gif}")
    bad = [r for r in final if r.status == "ERROR" or (r.status == "FAIL" and not a.allow_fail)
           or (r.status == "FLAKY" and a.fail_on_flaky)]
    sys.exit(1 if bad else 0)
