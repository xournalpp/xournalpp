"""Plain data shared by the scheduler, the session workers and the reports."""
from dataclasses import dataclass, field
from typing import TypedDict

STATUSES = ("PASS", "FLAKY", "FAIL", "ERROR", "SKIP")


class Check(TypedDict):
    ok: bool
    msg: str
    detail: str


class ResultDict(TypedDict):
    """One scenario result as it crosses the worker pipe (JSON); mirrors e2elib.Result."""
    name: str
    group: str
    status: str
    seconds: float
    checks: list[Check]
    shots: list[list[str]]
    error: str
    notes: list[str]
    t_start: float
    t_end: float


@dataclass
class ScenarioResult:
    name: str
    group: str
    status: str
    seconds: float
    checks: list[Check]
    shots: list[tuple[str, str]]
    error: str = ""
    notes: list[str] = field(default_factory=lambda: [])
    t_start: float = 0.0
    t_end: float = 0.0


def as_result(d: ResultDict) -> ScenarioResult:
    return ScenarioResult(name=d["name"], group=d["group"], status=d["status"], seconds=d["seconds"],
                          checks=d["checks"], shots=[(s[0], s[1]) for s in d["shots"]], error=d["error"] or "",
                          notes=d["notes"], t_start=d["t_start"], t_end=d["t_end"])


def error_result(name: str, group: str, msg: str) -> ResultDict:
    return {"name": name, "group": group, "status": "ERROR", "seconds": 0.0, "checks": [], "shots": [],
            "notes": [], "error": msg, "t_start": 0.0, "t_end": 0.0}
