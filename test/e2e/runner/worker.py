"""Session worker: one process owning one private compositor + bus, running scenarios on request.

Protocol (JSON lines): the scheduler writes {"cmd": "run", "name": ...} / {"cmd": "quit"} to stdin; the worker answers on
the original stdout with {"ev": "ready"}, {"ev": "result", "result": {...}, "session_dead": bool} or {"ev": "fatal", ...}.
Scenario chatter goes to stderr (the scheduler redirects it to a per-worker log).

e2elib is reached through `Any` on purpose: it is the (still untyped) scenario library, and this keeps its typing state
out of the runner. Only the few members used here are described by the Protocols below.
"""
import argparse
import dataclasses
import importlib
import json
import os
import signal
import sys
import traceback
from collections.abc import Callable, Sequence
from pathlib import Path
from typing import Any, NoReturn, Protocol

SCENARIO_MODULES = ["scenarios_core", "scenarios_tools", "scenarios_input", "scenarios_fork", "scenarios_ux",
                    "scenarios_keys", "scenarios_dialogs_latex", "scenarios_dialogs_small",
                    "scenarios_dialogs_prefs", "scenarios_dialogs_misc", "scenarios_papercolor",
                    "scenarios_print", "scenarios_pdflinks"]

ScenarioFn = Callable[[Any], None]
Scenario = tuple[str, str, ScenarioFn]


class SessionLike(Protocol):
    """The part of e2elib.Session the worker touches."""
    procs: list[Any]       # subprocess.Popen: private bus, compositor
    inj: Any               # e2elib.Injector (has .proc: Popen)

    def start(self) -> None: ...
    def stop(self) -> None: ...


def load_scenarios(here: Path) -> list[Scenario]:
    """Import every scenario module (they register themselves); returns e2elib.SCENARIOS (name, group, fn)."""
    if str(here) not in sys.path:
        sys.path.insert(0, str(here))
    lib: Any = importlib.import_module("e2elib")
    for m in SCENARIO_MODULES:
        if (here / f"{m}.py").exists():
            importlib.import_module(m)
    scenarios: list[Scenario] = lib.SCENARIOS
    return scenarios


def session_alive(sess: SessionLike) -> bool:
    """All processes the session owns (bus, compositor, input injector) are still running."""
    return all(p.poll() is None for p in sess.procs) and sess.inj.proc.poll() is None


def _terminate(*_: object) -> NoReturn:
    sys.exit(143)       # lets the `finally` below stop the session


def _drop_virtualenv() -> None:
    """Scenarios and the app must see the system `python3` (gi, ...), not the uv environment this runner runs in."""
    venv = os.environ.pop("VIRTUAL_ENV", None)
    if venv:
        keep = [p for p in os.environ.get("PATH", "").split(os.pathsep) if p and Path(p) != Path(venv) / "bin"]
        os.environ["PATH"] = os.pathsep.join(keep)


def main(argv: Sequence[str], here: Path) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--worker", action="store_true")
    ap.add_argument("--build-dir", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--log-root", required=True, help="dir for per-session logs (cage.log, raw video)")
    ap.add_argument("--inject")
    ap.add_argument("--renderer")
    ap.add_argument("--fps", type=int, default=20)
    ap.add_argument("--video", action="store_true")
    a = ap.parse_args(list(argv))
    build_dir: str = a.build_dir
    out: str = a.out
    log_root: str = a.log_root
    inject: str | None = a.inject
    renderer: str | None = a.renderer
    fps: int = a.fps
    video: bool = a.video

    proto = os.fdopen(os.dup(1), "w", buffering=1)
    os.dup2(2, 1)
    sys.stdout = sys.stderr

    def send(obj: dict[str, Any]) -> None:
        proto.write(json.dumps(obj) + "\n")
        proto.flush()

    signal.signal(signal.SIGTERM, _terminate)
    _drop_virtualenv()
    registry = {n: (g, fn) for n, g, fn in load_scenarios(here)}
    lib: Any = importlib.import_module("e2elib")
    art = Path(out)
    sess: SessionLike | None = None

    try:
        try:
            # video: the raw capture must land in the artifact dir, where the report picks it up
            sess = lib.Session(Path(build_dir), art, video=video, fps=fps, renderer=renderer, inject=inject,
                               log_dir=art if video else Path(log_root))
            assert sess is not None
            sess.start()
        except Exception as e:
            send({"ev": "fatal", "error": f"session start failed: {e}"})
            return 3
        send({"ev": "ready", "pid": os.getpid()})
        for line in sys.stdin:
            msg: dict[str, Any] = json.loads(line)
            if msg["cmd"] == "quit":
                break
            name: str = msg["name"]
            group, fn = registry[name]
            r: Any = lib.run_scenario(sess, name, group, fn, art)
            dead = not session_alive(sess)
            send({"ev": "result", "session_dead": dead, "result": dataclasses.asdict(r)})
            if dead:  # the scheduler starts a fresh worker (new bus + compositor) and requeues the scenario once
                break
    except SystemExit:
        raise
    except BaseException:
        send({"ev": "fatal", "error": traceback.format_exc()})
        return 4
    finally:
        if sess is not None:
            try:
                sess.stop()
            except Exception:
                pass
    return 0
