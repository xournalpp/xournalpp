"""Display-free checks of the scheduling policy (`e2e.py --selftest`) and a scaler trace (`--simulate-scaler`)."""
import tempfile
from collections.abc import Callable
from pathlib import Path

from . import policy
from .policy import MB, Scaler


def _trace(name: str) -> list[tuple[int, int, float]]:
    """Synthetic measurements: list of (seconds, available MB, load1)."""
    calm = [(t, 6000, 3.0) for t in range(0, 40, 2)]
    ram = [(t, 6000 if t < 20 else 900 if t < 50 else 6000, 3.0) for t in range(0, 140, 2)]
    load = [(t, 6000, 3.0 if t < 20 else 12.0 if t < 80 else 2.0) for t in range(0, 220, 2)]
    return {"calm": calm, "ram": ram, "load": load}[name]


def simulate(which: str = "all", out: Callable[[str], object] = print) -> int:
    for name in (["ram", "load", "calm"] if which == "all" else [which]):
        sc = Scaler(cap=4, ncpu=8)
        out(f"-- trace '{name}' (cap 4, 8 cpus)")
        for t, avail, load in _trace(name):
            _, why = sc.update(t, avail * MB, load, 600 * MB)
            if why:
                out(f"t={t:4d}s avail={avail:5d} MB load={load:4.1f} -> {why}")
        out(f"   final target {sc.target}")
    return 0


def run(out: Callable[[str], object] = print) -> int:
    fails: list[str] = []

    def check(cond: bool, msg: str) -> None:
        out(f"{'ok  ' if cond else 'FAIL'} {msg}")
        if not cond:
            fails.append(msg)

    # ordering: longest first, unknown get the median, ties keep registry order
    names = ["a", "b", "c", "d", "e"]
    est = policy.estimates(names, {"a": 5.0, "c": 20.0, "d": 9.0})
    check(est["b"] == 9.0 and est["e"] == 9.0, "unknown scenarios get the median of the known ones")
    check(policy.order_longest_first(names, est) == ["c", "b", "d", "e", "a"], "longest-first order, stable ties")
    check(policy.estimates(["x"], {})["x"] == 10.0, "no history -> flat default")

    # timings EMA, merged with scenarios that did not run
    blob = policy.update_timings({}, {"a": 10.0})
    blob = policy.update_timings(blob, {"a": 20.0, "b": 4.0})
    check(abs(blob["a"]["ema"] - 14.0) < 0.01 and blob["a"]["runs"] == 2, "EMA blends old and new duration")
    check("b" in blob and policy.update_timings(blob, {})["a"] == blob["a"], "unrun scenarios keep their entry")
    with tempfile.TemporaryDirectory() as d:
        policy.save_timings(Path(d), blob)
        check(policy.load_timings(Path(d)) == blob, "timings file round-trips")

    # worker count
    n, _ = policy.default_jobs(8, 4, 12000 * MB, 0.5, 600 * MB, 166)
    check(n == 4, f"8 logical/4 physical cores, idle -> 4 sessions (got {n})")
    n, _ = policy.default_jobs(32, 16, 60000 * MB, 0.5, 600 * MB, 166)
    check(n == 8, f"big machine is capped at 8 (got {n})")
    n, _ = policy.default_jobs(8, 4, 2500 * MB, 0.5, 600 * MB, 166)
    check(n == 1, f"2.5 GB free -> RAM limits to 1 session (got {n})")
    n, _ = policy.default_jobs(8, 4, 12000 * MB, 6.0, 600 * MB, 166)
    check(n == 2, f"load 6 on 8 cores -> 2 sessions (got {n})")
    n, _ = policy.default_jobs(8, 4, 12000 * MB, 6.0, 600 * MB, 166, load_aware=False)
    check(n == 4, f"capacity ignores the instantaneous load: busy 8 cores still -> 4 sessions (got {n})")
    n, _ = policy.default_jobs(2, 2, 12000 * MB, 0.1, 600 * MB, 166)
    check(n == 1, f"2 cores -> 1 session (got {n})")
    n, _ = policy.default_jobs(8, 4, 12000 * MB, 0.5, 600 * MB, 2)
    check(n == 2, f"never more sessions than scenarios (got {n})")

    # footprint refinement
    fp = policy.FootprintEstimator()
    check(fp.value() == policy.INITIAL_FOOTPRINT, "footprint starts at the estimate")
    fp.observe("a", 900 * MB)
    fp.observe("a", 700 * MB)
    fp.observe("b", 1100 * MB)
    check(fp.value() == 1000 * MB, "footprint = mean of per-session peak RSS")

    # scaler
    sc = Scaler(cap=4, ncpu=8)
    t = 0
    sc.update(t, 6000 * MB, 3.0, 600 * MB)
    _, why = sc.update(2, 800 * MB, 3.0, 600 * MB)
    check(sc.target == 3 and why is not None and "low memory" in why, "memory below the reserve scales down by one")
    _, why = sc.update(4, 800 * MB, 3.0, 600 * MB)
    check(sc.target == 3 and why is None, "cooldown: no second step right away")
    for t in range(20, 60, 2):
        sc.update(t, 800 * MB, 3.0, 600 * MB)
    check(sc.target == 1, f"sustained memory pressure keeps scaling down to the floor of 1 (got {sc.target})")
    for t in range(60, 400, 2):
        sc.update(t, 800 * MB, 3.0, 600 * MB)
    check(sc.target == 1, "never below one session")
    for t in range(400, 700, 2):
        sc.update(t, 6000 * MB, 2.0, 600 * MB)
    check(sc.target == 4, f"scales back up once pressure clears, never above the cap (got {sc.target})")
    sc = Scaler(cap=4, ncpu=8)
    for t in range(0, 16, 2):
        sc.update(t, 6000 * MB, 12.0, 600 * MB)
    check(sc.target == 4, "short load spike (< hold time) does not scale down")
    for t in range(16, 40, 2):
        sc.update(t, 6000 * MB, 12.0, 600 * MB)
    check(sc.target < 4, "load above the core count for a while scales down")
    out("selftest: " + ("FAILED " + str(len(fails)) if fails else "all ok"))
    return 1 if fails else 0
