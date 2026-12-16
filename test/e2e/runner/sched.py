"""Dynamic scheduler: a work queue pulled by N long-lived session workers, with adaptive worker count."""
import collections
import json
import os
import queue
import signal
import subprocess
import threading
import time
from collections.abc import Callable
from dataclasses import dataclass
from pathlib import Path
from typing import IO, Any, cast

import psutil

from .model import ResultDict, error_result
from .policy import FootprintEstimator, Scaler
from .ui import UI

SPAWN_TIMEOUT = 90.0       # compositor + bus + injector must be up by then
SAMPLE_PERIOD = 2.0
Message = dict[str, Any]


@dataclass
class Job:
    name: str
    group: str
    est: float


@dataclass
class SchedConfig:
    worker_cmd: Callable[[str, int], list[str]]    # (pass label, slot) -> argv of a session worker
    art: Path
    scenario_timeout: float


class WorkerProc:
    """A session worker subprocess (own process group, so compositor/bus/app die with it)."""

    def __init__(self, cmd: list[str], log_path: Path):
        log_path.parent.mkdir(parents=True, exist_ok=True)
        self.log: IO[bytes] = open(log_path, "ab")
        self.p: subprocess.Popen[str] = subprocess.Popen(
            cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log, text=True, bufsize=1,
            start_new_session=True)
        self.q: queue.Queue[Message | None] = queue.Queue()
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self) -> None:
        assert self.p.stdout is not None
        for line in self.p.stdout:
            try:
                self.q.put(cast(Message, json.loads(line)))
            except ValueError:
                pass
        self.q.put(None)    # EOF

    def get(self, timeout: float) -> Message | None:
        """Next message, None on EOF; raises queue.Empty on timeout."""
        return self.q.get(timeout=timeout)

    def send(self, obj: Message) -> bool:
        try:
            assert self.p.stdin is not None
            self.p.stdin.write(json.dumps(obj) + "\n")
            self.p.stdin.flush()
            return True
        except (OSError, ValueError):
            return False

    def _killpg(self, sig: signal.Signals) -> None:
        try:
            os.killpg(self.p.pid, sig)
        except (ProcessLookupError, PermissionError):
            pass

    def close(self, grace: float = 120.0) -> None:
        """Ask the worker to finish its session; escalate to SIGTERM/SIGKILL; then sweep the process group."""
        self.send({"cmd": "quit"})
        try:
            self.p.wait(timeout=grace)
        except subprocess.TimeoutExpired:
            self._killpg(signal.SIGTERM)
            try:
                self.p.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self._killpg(signal.SIGKILL)
                self.p.wait()
        self._killpg(signal.SIGKILL)
        self.log.close()

    def kill(self) -> None:
        self._killpg(signal.SIGKILL)
        try:
            self.p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            pass
        self.log.close()


class Scheduler:
    """Runs one pass over `jobs` (already ordered longest-first). Results: {name: result dict}."""

    def __init__(self, cfg: SchedConfig, ui: UI, label: str = ""):
        self.cfg = cfg
        self.ui = ui
        self.label = label
        self.cv = threading.Condition()
        self.queue: collections.deque[Job] = collections.deque()
        self.running: dict[int, Job] = {}      # slot -> job being executed
        self.procs: dict[int, WorkerProc] = {}
        self.results: dict[str, ResultDict] = {}
        self.target: int = 1
        self.dead_slots: int = 0
        self.abort = False
        self.finished = False
        self.peak = 0                          # most sessions busy at the same time
        self.min_target = 1
        self.footprint = FootprintEstimator()
        self.scaler: Scaler | None = None

    # -- public ------------------------------------------------------------------------------------------------
    def run(self, jobs: list[Job], workers: int, adaptive: bool, initial: int | None = None) -> dict[str, ResultDict]:
        """At most `workers` sessions (also the cap the scaler never exceeds); `adaptive` lets the scaler pause some.
        `initial` (default: `workers`) is how many sessions start pulling work; the scaler may grow it up to the cap."""
        self.queue.extend(jobs)
        start = max(1, min(initial if initial is not None else workers, workers))
        self.target = self.min_target = start
        self.ui.begin_pass(self.label, len(jobs), workers, {j.name: j.est for j in jobs})
        slots = [threading.Thread(target=self._slot, args=(i,), daemon=True) for i in range(workers)]
        self.scaler = Scaler(cap=workers, ncpu=psutil.cpu_count() or 1)
        self.scaler.target = start
        threading.Thread(target=self._monitor, args=(adaptive,), daemon=True).start()
        for t in slots:
            t.start()
        try:
            for t in slots:
                while t.is_alive():
                    t.join(0.5)
        except KeyboardInterrupt:
            self.abort = True
            with self.cv:
                self.cv.notify_all()
            for p in list(self.procs.values()):
                p.kill()
            raise
        finally:
            self.finished = True
        for j in jobs:      # nothing left that could run it (every session failed to start)
            if j.name not in self.results:
                self.results[j.name] = error_result(
                    j.name, j.group, "no working E2E session could be started; see the sessions/ logs")
        return self.results

    # -- worker slot -------------------------------------------------------------------------------------------
    def _slot(self, idx: int) -> None:
        proc: WorkerProc | None = None
        streak = 0
        while True:
            job: Job | None = None
            with self.cv:
                while True:
                    if self.abort or (not self.queue and not self.running):
                        act = "exit"
                        break
                    if self.queue and idx < self.target + self.dead_slots:
                        job = self.queue.popleft()
                        self.running[idx] = job
                        act = "run"
                        break
                    if proc is not None:
                        act = "park"
                        break
                    self.cv.wait(0.5)
            if act == "exit":
                break
            if act == "park" and proc is not None:
                paused = idx >= self.target + self.dead_slots
                self.ui.worker_state(idx, "stopping")
                self._stop(idx, proc)
                proc = None
                self.ui.worker_state(idx, "paused" if paused else "idle")
                continue
            if job is None:
                continue
            res, proc, spawned = self._execute(idx, proc, job)
            streak = 0 if spawned else streak + 1
            with self.cv:
                self.running.pop(idx, None)
                self.results[job.name] = res
                if streak >= 3:
                    self.dead_slots += 1
                self.cv.notify_all()
            self.ui.result(idx, res)
            if streak >= 3:
                self.ui.info(f"session slot {idx} cannot start a compositor (3 failures); giving up on it")
                self.ui.worker_state(idx, "failed")
                break
        if proc is not None:
            self.ui.worker_state(idx, "stopping")
            self._stop(idx, proc)
        if streak < 3:
            self.ui.worker_state(idx, "done")

    def _stop(self, idx: int, proc: WorkerProc) -> None:
        self.procs.pop(idx, None)
        proc.close()

    def _spawn(self, idx: int) -> tuple[WorkerProc | None, str]:
        self.ui.worker_state(idx, "starting")
        proc = WorkerProc(self.cfg.worker_cmd(self.label, idx), self.cfg.art / "sessions" / f"{self.label}w{idx}.log")
        try:
            msg = proc.get(SPAWN_TIMEOUT)
        except queue.Empty:
            msg = {"ev": "fatal", "error": f"no ready message within {SPAWN_TIMEOUT:.0f}s"}
        if msg is not None and msg.get("ev") == "ready":
            self.procs[idx] = proc
            return proc, ""
        proc.kill()
        return None, str((msg or {}).get("error", "worker exited during start-up"))

    def _execute(self, idx: int, proc: WorkerProc | None, job: Job) -> tuple[ResultDict, WorkerProc | None, bool]:
        """Run one job; restart the session and retry once if it dies. -> (result, worker, session started)"""
        why = ""
        spawned = False
        for attempt in (0, 1):
            if proc is None:
                proc, err = self._spawn(idx)
                if proc is None:
                    why = f"session start failed: {err.strip().splitlines()[-1] if err.strip() else '?'}"
                    self.ui.info(f"worker {idx}: {why}")
                    continue
            spawned = True
            self.ui.worker_state(idx, "running", job.name)
            self.peak = max(self.peak, len(self.running))
            res, dead, why = self._ask(proc, job)
            if res is not None and not dead:
                return res, proc, True
            if res is None:
                proc.kill()
            else:
                proc.close(grace=10)
            self.procs.pop(idx, None)
            proc = None
            if attempt == 0:
                self.ui.info(f"worker {idx}: session died during {job.name} ({why}); restarting, retrying once")
            elif res is not None:
                res["notes"].append("E2E session died while running this scenario (twice)")
                return res, None, True
        return error_result(job.name, job.group, f"session crashed twice running this scenario ({why})"), proc, spawned

    def _ask(self, proc: WorkerProc, job: Job) -> tuple[ResultDict | None, bool, str]:
        """-> (result | None, session_dead, reason)"""
        if not proc.send({"cmd": "run", "name": job.name}):
            return None, True, "worker pipe closed"
        deadline = time.monotonic() + self.cfg.scenario_timeout
        while True:
            try:
                msg = proc.get(max(0.1, deadline - time.monotonic()))
            except queue.Empty:
                return None, True, f"timed out after {self.cfg.scenario_timeout:.0f}s"
            if msg is None:
                return None, True, f"worker exited with {proc.p.poll()}"
            ev = msg.get("ev")
            if ev == "result":
                return cast(ResultDict, msg["result"]), bool(msg.get("session_dead")), "compositor/bus/injector exited"
            if ev == "fatal":
                text = str(msg.get("error", "fatal")).strip()
                return None, True, text.splitlines()[-1] if text else "fatal"

    # -- resource monitor --------------------------------------------------------------------------------------
    @staticmethod
    def _tree_rss(pid: int) -> int:
        try:
            p = psutil.Process(pid)
            total = 0
            for q in [p, *p.children(recursive=True)]:
                try:
                    total += q.memory_info().rss
                except (psutil.NoSuchProcess, psutil.AccessDenied):
                    pass
            return total
        except (psutil.NoSuchProcess, psutil.AccessDenied):
            return 0

    def _monitor(self, adaptive: bool) -> None:
        t0 = time.monotonic()
        scaler = self.scaler
        assert scaler is not None
        while not self.finished and not self.abort:
            now = time.monotonic() - t0
            for idx, proc in list(self.procs.items()):
                if idx in self.running:
                    self.footprint.observe((idx, proc.p.pid), self._tree_rss(proc.p.pid))
            avail = int(psutil.virtual_memory().available)
            load1 = os.getloadavg()[0]
            fp = self.footprint.value()
            why: str | None = None
            if adaptive:
                with self.cv:
                    new, why = scaler.update(now, avail, load1, fp)
                    if new != self.target:
                        self.target = new
                        self.min_target = min(self.min_target, new)
                        self.cv.notify_all()
            if why:
                self.ui.scale(why)
            self.ui.stats(len(self.running), self.target, avail, load1, fp)
            time.sleep(SAMPLE_PERIOD)
