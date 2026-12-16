"""Progress output interface and the plain (line-per-event) implementation used on pipes, CI and ctest."""
import sys
import threading
from collections.abc import Mapping, Sequence
from typing import Protocol

from .model import ResultDict, ScenarioResult


class UI(Protocol):
    """What the scheduler / CLI report to. Implementations must be thread safe."""

    live: bool

    def start(self) -> None: ...
    def stop(self) -> None: ...
    def info(self, msg: str) -> None: ...
    def begin_pass(self, label: str, total: int, workers: int, est: Mapping[str, float]) -> None: ...
    def worker_state(self, idx: int, state: str, scenario: str | None = None) -> None: ...
    def stats(self, active: int, target: int, avail: int, load: float, footprint: int) -> None: ...
    def scale(self, msg: str) -> None: ...
    def result(self, idx: int, r: ResultDict) -> None: ...
    def summary(self, results: Sequence[ScenarioResult], text: str, extra: str) -> None: ...


def result_lines(r: ResultDict) -> list[str]:
    """The per-scenario detail lines shared by both outputs (same text as the old runner)."""
    ok = sum(1 for c in r["checks"] if c["ok"])
    lines = [f"{r['status']:5} {r['name']} ({ok}/{len(r['checks'])} checks, {r['seconds']:.1f}s)"]
    for c in r["checks"]:
        if not c["ok"]:
            lines.append(f"        FAIL: {c['msg']} {c['detail']}")
    if r["error"]:
        lines.append("        " + r["error"].strip().splitlines()[0])
    return lines


def fmt_dur(s: float) -> str:
    n = int(max(0.0, s))
    return f"{n // 60}:{n % 60:02d}"


class PlainUI:
    """One line per event on stdout; safe for logs."""

    live = False

    def __init__(self) -> None:
        self.lock = threading.Lock()
        self.label = ""

    def start(self) -> None:
        pass

    def stop(self) -> None:
        pass

    def worker_state(self, idx: int, state: str, scenario: str | None = None) -> None:
        pass

    def stats(self, active: int, target: int, avail: int, load: float, footprint: int) -> None:
        pass

    def info(self, msg: str) -> None:
        with self.lock:
            print(f"[e2e] {msg}", flush=True)

    def begin_pass(self, label: str, total: int, workers: int, est: Mapping[str, float]) -> None:
        self.label = label

    def scale(self, msg: str) -> None:
        self.info(msg)

    def result(self, idx: int, r: ResultDict) -> None:
        with self.lock:
            lines = result_lines(r)
            print(f"[{self.label}{idx}] [e2e] {lines[0]}", flush=True)
            for ln in lines[1:]:
                print(ln, flush=True)

    def summary(self, results: Sequence[ScenarioResult], text: str, extra: str) -> None:
        print("\n" + text, flush=True)


def make_ui(force_plain: bool = False) -> UI:
    """Rich live panel on a TTY (if rich is installed), plain lines otherwise."""
    if not force_plain and sys.stdout.isatty():
        try:
            from .rich_ui import RichUI
            return RichUI()
        except ImportError:
            pass
    return PlainUI()
