"""Pure scheduling policy (no I/O besides the timings file): ordering, worker count, adaptive scaling."""
import json
import math
import statistics
from collections.abc import Iterable
from pathlib import Path
from typing import Hashable, TypedDict

MB = 1024 * 1024
INITIAL_FOOTPRINT = 600 * MB      # per session (compositor + bus + injector + python worker + app), before measuring
RAM_RESERVE = 1536 * MB           # stop pulling work when less than this is available
EMA_ALPHA = 0.4


class Timing(TypedDict):
    ema: float
    last: float
    runs: int


# -- timings -----------------------------------------------------------------------------------------------------
def load_timings(art: Path) -> dict[str, Timing]:
    """Stored timings {scenario: {ema, last, runs}}; falls back to the durations in the previous results.json."""
    try:
        stored: dict[str, Timing] = json.loads((art / "e2e-timings.json").read_text())["scenarios"]
        return stored
    except (OSError, ValueError, KeyError, TypeError):
        pass
    try:
        rows: list[dict[str, object]] = json.loads((art / "results.json").read_text())["results"]
        return {str(r["name"]): {"ema": float(str(r["seconds"])), "last": float(str(r["seconds"])), "runs": 0}
                for r in rows if r.get("seconds")}
    except (OSError, ValueError, KeyError, TypeError):
        return {}


def ema_of(blob: dict[str, Timing]) -> dict[str, float]:
    return {n: v["ema"] for n, v in blob.items()}


def update_timings(blob: dict[str, Timing], durations: dict[str, float]) -> dict[str, Timing]:
    """Blend this run's durations into the stored EMAs; scenarios that did not run are kept."""
    out: dict[str, Timing] = {n: Timing(ema=v["ema"], last=v["last"], runs=v["runs"]) for n, v in blob.items()}
    for n, sec in durations.items():
        prev = out.get(n)
        ema = sec if prev is None else EMA_ALPHA * sec + (1 - EMA_ALPHA) * prev["ema"]
        out[n] = {"ema": round(ema, 2), "last": round(sec, 2), "runs": (prev["runs"] + 1) if prev else 1}
    return out


def save_timings(art: Path, blob: dict[str, Timing]) -> None:
    (art / "e2e-timings.json").write_text(json.dumps({"version": 1, "scenarios": blob}, indent=1, sort_keys=True))


def estimates(names: Iterable[str], timings: dict[str, float], default: float = 10.0) -> dict[str, float]:
    """Expected duration per scenario; unknown scenarios get the median of the known ones."""
    names = list(names)
    known = [timings[n] for n in names if n in timings]
    fill = statistics.median(known) if known else default
    return {n: timings.get(n, fill) for n in names}


def order_longest_first(names: Iterable[str], est: dict[str, float]) -> list[str]:
    """Longest expected duration first (stable: ties keep registry order)."""
    names = list(names)
    idx = {n: i for i, n in enumerate(names)}
    return sorted(names, key=lambda n: (-est[n], idx[n]))


# -- worker count ------------------------------------------------------------------------------------------------
def default_jobs(cpu_logical: int, cpu_physical: int | None, avail: int, load1: float, footprint: int,
                n_scenarios: int, max_jobs: int = 8, load_aware: bool = True) -> tuple[int, str]:
    """(number of sessions, human-readable reason). Limits: CPU, free RAM, current load, scenario count, max_jobs.

    With ``load_aware=False`` the instantaneous load is ignored: that is the *capacity* of the machine (the cap the
    adaptive scaler may grow back to), whereas the load-aware count is only where a run starts."""
    cpu_physical = cpu_physical or cpu_logical
    effective = cpu_physical + (cpu_logical - cpu_physical) / 2          # SMT siblings count half
    by_cpu = max(1, min(cpu_logical - 1, int(effective / 1.5)))          # a session wants ~1.5 cores while it works
    by_ram = max(1, int((avail - RAM_RESERVE) // footprint))
    by_load = max(1, cpu_logical - math.ceil(load1)) if load_aware else cpu_logical
    n = max(1, min(max_jobs, by_cpu, by_ram, by_load, n_scenarios))
    why = (f"cpu={by_cpu} ({cpu_logical} logical/{cpu_physical} physical) ram={by_ram} "
           f"({avail // MB} MB free, ~{footprint // MB} MB/session) load={by_load} (load1 {load1:.1f}) "
           f"max={max_jobs} scenarios={n_scenarios}")
    return n, why


class FootprintEstimator:
    """Per-session memory: peak RSS of each worker's process tree, averaged; starts from INITIAL_FOOTPRINT."""

    def __init__(self, initial: int = INITIAL_FOOTPRINT):
        self.initial = initial
        self.peaks: dict[Hashable, int] = {}

    def observe(self, key: Hashable, rss: int) -> None:
        if rss > self.peaks.get(key, 0):
            self.peaks[key] = rss

    def value(self) -> int:
        good = [v for v in self.peaks.values() if v > 100 * MB]
        return int(sum(good) / len(good)) if good else self.initial


# -- adaptive scaling --------------------------------------------------------------------------------------------
class Scaler:
    """Decides how many sessions may pull work. Scales down by one on memory pressure or sustained overload, back up
    by one after a calm period; never above `cap`, never below 1. Pure: time and measurements are passed in."""

    def __init__(self, cap: int, ncpu: int, reserve: int = RAM_RESERVE, load_hold: float = 20.0,
                 calm_hold: float = 30.0, cooldown: float = 12.0):
        self.cap = cap
        self.ncpu = ncpu
        self.reserve = reserve
        self.load_hold = load_hold
        self.calm_hold = calm_hold
        self.cooldown = cooldown
        self.target = cap
        self._last_change = -1e9
        self._overload_since: float | None = None
        self._calm_since: float | None = None

    def update(self, now: float, avail: int, load1: float, footprint: int) -> tuple[int, str | None]:
        """Feed one measurement; returns (target, reason) where reason is None if unchanged."""
        ram_low = avail < self.reserve
        if load1 <= self.ncpu:
            self._overload_since = None
        elif self._overload_since is None:
            self._overload_since = now
        over_since = self._overload_since
        overloaded = over_since is not None and now - over_since >= self.load_hold
        calm = avail > self.reserve + footprint and load1 < 0.75 * self.ncpu
        if not calm:
            self._calm_since = None
        elif self._calm_since is None:
            self._calm_since = now
        calm_since = self._calm_since
        if now - self._last_change < self.cooldown:
            return self.target, None
        if (ram_low or overloaded) and self.target > 1:
            self.target -= 1
            self._last_change = now
            self._calm_since = None
            if ram_low:
                why = f"low memory ({avail // MB} MB available < {self.reserve // MB} MB)"
            else:
                why = f"load {load1:.1f} above {self.ncpu} cores for {now - (over_since or now):.0f}s"
            return self.target, f"scale down to {self.target}: {why}"
        if calm_since is not None and self.target < self.cap and now - calm_since >= self.calm_hold:
            self.target += 1
            self._last_change = now
            self._calm_since = now
            return self.target, (f"scale up to {self.target}: pressure cleared ({avail // MB} MB available, "
                                 f"load {load1:.1f})")
        return self.target, None
