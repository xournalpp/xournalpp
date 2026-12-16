"""Live terminal panel (rich): one row per session worker, progress with ETA, counters, scaling events."""
import threading
import time
from collections.abc import Mapping, Sequence

from rich.console import Console, Group
from rich.live import Live
from rich.progress_bar import ProgressBar
from rich.table import Table
from rich.text import Text

from .model import STATUSES, ResultDict, ScenarioResult
from .report import total_line
from .ui import fmt_dur, result_lines

STYLE = {"PASS": "green", "FLAKY": "yellow", "FAIL": "red", "ERROR": "bold red", "SKIP": "dim"}
STATE_STYLE = {"running": "green", "paused": "magenta", "idle": "dim", "done": "dim", "failed": "red"}
MB = 1 << 20


class RichUI:
    live = True

    def __init__(self) -> None:
        self.console = Console(highlight=False)
        self.lock = threading.RLock()
        self.live_ctx: Live | None = None
        self.workers: dict[int, tuple[str, str | None, float]] = {}   # idx -> (state, scenario, since)
        self.events: list[str] = []
        self.label = ""
        self.total = 0
        self.done = 0
        self.est: dict[str, float] = {}
        self.est_total = 0.0
        self.est_done = 0.0
        self.counts = {k: 0 for k in STATUSES}
        self.pass_t0 = time.monotonic()
        self.sysinfo: tuple[int, int, int, float, int] | None = None   # active, target, avail, load, footprint

    # -- UI protocol -------------------------------------------------------------------------------------------
    def start(self) -> None:
        self.live_ctx = Live(self, console=self.console, refresh_per_second=4, transient=True)
        self.live_ctx.start()

    def stop(self) -> None:
        if self.live_ctx is not None:
            self.live_ctx.stop()
            self.live_ctx = None

    def _event(self, msg: str) -> None:
        with self.lock:
            self.events = [*self.events, f"{time.strftime('%H:%M:%S')} {msg}"][-6:]

    def info(self, msg: str) -> None:
        self._event(msg)
        self.console.print(f"[dim]\\[e2e][/dim] {msg}", markup=True)

    def begin_pass(self, label: str, total: int, workers: int, est: Mapping[str, float]) -> None:
        with self.lock:
            self.label = label
            self.total = total
            self.done = 0
            self.est = dict(est)
            self.est_total = sum(est.values())
            self.est_done = 0.0
            self.counts = {k: 0 for k in STATUSES}
            self.pass_t0 = time.monotonic()
            self.workers = {i: ("starting", None, time.monotonic()) for i in range(workers)}

    def worker_state(self, idx: int, state: str, scenario: str | None = None) -> None:
        with self.lock:
            self.workers[idx] = (state, scenario, time.monotonic())

    def stats(self, active: int, target: int, avail: int, load: float, footprint: int) -> None:
        with self.lock:
            self.sysinfo = (active, target, avail, load, footprint)

    def scale(self, msg: str) -> None:
        self._event(msg)
        self.console.print(f"[magenta]scale[/magenta] {msg}", markup=True)

    def result(self, idx: int, r: ResultDict) -> None:
        with self.lock:
            self.done += 1
            self.counts[r["status"]] = self.counts.get(r["status"], 0) + 1
            self.est_done += self.est.get(r["name"], r["seconds"])
        if r["status"] != "PASS":       # passes only show up in the counters and the final table
            lines = result_lines(r)
            style = STYLE.get(r["status"], "")
            self.console.print(Text(lines[0], style=style))
            for ln in lines[1:]:
                self.console.print(Text(ln))

    def summary(self, results: Sequence[ScenarioResult], text: str, extra: str) -> None:
        tbl = Table(box=None, header_style="bold")
        for col in ("SCENARIO", "GROUP", "STATUS", "CHECKS", "TIME"):
            tbl.add_column(col, justify="right" if col == "TIME" else "left", no_wrap=True)
        for r in results:
            ok = sum(1 for c in r.checks if c["ok"])
            tbl.add_row(r.name, r.group, Text(r.status, style=STYLE.get(r.status, "")), f"{ok}/{len(r.checks)}",
                        f"{r.seconds:5.1f}s")
        self.console.print()
        self.console.print(tbl)
        # TOTAL / wall time stay plain text: humans and scripts grep them
        print(total_line(results) + extra, flush=True)

    # -- rendering ---------------------------------------------------------------------------------------------
    def _eta(self) -> float:
        now = time.monotonic()
        running = [w for w in self.workers.values() if w[0] == "running"]
        remaining = self.est_total - self.est_done
        for _, scen, since in running:     # time already spent on running scenarios is not "remaining"
            if scen is not None:
                remaining -= min(now - since, self.est.get(scen, 0.0))
        return max(0.0, remaining) / max(1, len(running))

    def __rich__(self) -> Group:
        with self.lock:
            now = time.monotonic()
            head = Table.grid(padding=(0, 2))
            head.add_row(Text(self.label or "e2e", style="bold"),
                         ProgressBar(total=max(1, self.total), completed=self.done, width=40),
                         Text(f"{self.done}/{self.total}  elapsed {fmt_dur(now - self.pass_t0)}  "
                              f"ETA ~{fmt_dur(self._eta())}"))
            c = self.counts
            counters = Text.assemble(("PASS ", "green"), (f"{c['PASS']}  ", "bold green"), ("FAIL ", "red"),
                                     (f"{c['FAIL'] + c['ERROR']}  ", "bold red"), ("FLAKY ", "yellow"),
                                     (f"{c['FLAKY']}  ", "bold yellow"))
            if self.sysinfo is not None:
                active, target, avail, load, fp = self.sysinfo
                counters.append(f"   sessions {active}/{target}  free {avail // MB} MB  load {load:.1f}  "
                                f"~{fp // MB} MB/session", style="dim")
            tbl = Table(box=None, show_header=True, header_style="dim", pad_edge=False)
            tbl.add_column("#", justify="right")
            tbl.add_column("state")
            tbl.add_column("scenario", overflow="ellipsis", no_wrap=True)
            tbl.add_column("time", justify="right")
            for idx in sorted(self.workers):
                state, scen, since = self.workers[idx]
                tbl.add_row(str(idx), Text(state, style=STATE_STYLE.get(state, "yellow")), scen or "",
                            fmt_dur(now - since) if state == "running" else "")
            parts: list[Table | Text] = [head, counters, tbl]
            if self.events:
                parts.append(Text("\n".join(self.events[-4:]), style="magenta dim"))
            return Group(*parts)
