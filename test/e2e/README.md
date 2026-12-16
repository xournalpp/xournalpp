# Xournal++ interactive E2E suite

Real-input end-to-end tests: every pointer / keyboard event goes through
`xopp-inject` (zwlr_virtual_pointer_v1 + zwp_virtual_keyboard_v1) into a private headless `cage`
compositor, i.e. the full path compositor -> wl_pointer/wl_keyboard -> GDK -> GtkEventController/Gesture ->
Xournal++ handlers. Assertions use the saved `.xopp` (gunzip + XML), `grim` screenshots and pixel probes.

    uv run scripts/e2e/e2e.py <build-dir> [scenario-regex] [options]
    scripts/e2e/run-e2e.sh <build-dir> ...        # same thing (shim: uv if present, else python3)
    cmake -DENABLE_E2E=ON ... && ctest --test-dir <build-dir> -L e2e --output-on-failure

`e2e.py` carries PEP 723 metadata (Python >= 3.11; numpy, rich, psutil), so `uv run` provisions the dependencies
itself. Without uv, install `numpy rich psutil` for `python3`; a missing module exits with 77 (ctest SKIPPED).

## Options

| option | meaning |
| --- | --- |
| `[scenario-regex]` / `--filter` | regex or substring on scenario name or group |
| `--list` | print the selected scenarios and exit |
| `-j N`, `--jobs N`, `XOPP_E2E_JOBS` | fixed number of parallel sessions (default: sized automatically, see below) |
| `--max-jobs N` | upper bound for the automatic session count (default 8) |
| `--no-adaptive` | do not scale sessions down under memory/CPU pressure |
| `--no-retry` | do not re-run failures alone |
| `--fail-on-flaky` | FLAKY (failed in the parallel pass, passed alone) counts as a failure |
| `--allow-fail` | exit 0 even if scenarios FAIL (ERRORs still fail) |
| `--no-video` | skip the screen recording (the video is only recorded with exactly one session) |
| `--renderer R`, `XOPP_E2E_GSK_RENDERER` | force `GSK_RENDERER` for the app |
| `--fps N`, `--out DIR` | capture frame rate, artifact directory (default `<build>/e2e-artifacts`) |
| `--compare A.json B.json` | diff two `results.json` (status and per-check) |
| `--plain` | line-per-event output even on a terminal |
| `--scenario-timeout S` | kill a session stuck on one scenario for S seconds (default 600) |
| `--selftest`, `--simulate-scaler [ram\|load\|calm]` | check the scheduling policy without starting anything |

## Scheduling

* The suite is a work queue. N long-lived *session workers* each own one private `cage` compositor + D-Bus and pull the
  next scenario when they finish. Every scenario still gets a fresh app process and fresh `XDG_*` dirs.
* Order is longest-first, from `<out>/e2e-timings.json` (an exponential moving average per scenario, updated after every
  run; scenarios without history get the median). The timings survive the artifact wipe at the start of a run.
* Session count (when `-j` is not given) is the minimum of: CPU budget (physical cores + half the SMT siblings, 1.5 per
  session, at most cores-1), free RAM (minus a 1.5 GB reserve) over the per-session footprint (600 MB initially, then
  the measured RSS of the session process trees), cores minus the current 1-minute load, `--max-jobs` and the number
  of scenarios.
* While running, a monitor samples RAM and load every 2 s. If available RAM falls below the reserve, or the load stays
  above the core count for 20 s, one session stops pulling work (it finishes its scenario, then shuts down); one comes
  back after 30 s without pressure. It never goes above the initial count or below 1. Decisions are logged
  (`scale down to 3: low memory ...`).
* A session whose compositor/bus dies is restarted and its scenario retried once.
* After the main pass, failures are re-run with one session; pass-on-retry is reported as FLAKY.
* On a terminal a live panel shows one row per session, a progress bar with ETA, counters and scaling events. When
  stdout is not a TTY (CI, pipes) output is one line per event, `[k] [e2e] PASS name (n/m checks, 1.2s)`, ending in
  `TOTAL n: PASS=.. FLAKY=.. FAIL=.. ERROR=.. SKIP=..` and `wall time Ns with K sessions`.

## Notes

* Isolation: private session bus (no service activation), private `XDG_*`/`HOME`, `GSETTINGS_BACKEND=memory`,
  `GTK_USE_PORTAL=0`; the user's desktop session and settings are never touched.
* Requires: cage, grim, ffmpeg, dbus-daemon, wayland-scanner, cc, pkg-config, wayland-client + xkbcommon dev files
  (the `xopp-inject` helper is compiled into `<build>/e2e`, or `$E2E_HELPER_DIR`, when missing or older than its
  source), plus uv or python3 with numpy/rich/psutil (pdfinfo/pdftoppm optional). Missing tools -> exit 77.
* Layout assumptions: 1280x720 output, the default "Keyboard" layout (header-bar tool strip, floating colour palette,
  status line), fixture page 800x480 pt shown at 1:1. Scenarios drive the app without coordinates where they can
  (bare keys, accelerators, the Ctrl+K command palette via `T.tool`, `T.select_tool`, `T.color`, `T.command`); pointer
  coordinates are only used where the pointer is the point of the test, and live in `e2elib` (`KEYBOARD`,
  `KEYBOARD_MORE`, `STATUS`, `DROPDOWN`, `swatch_point`, `HEADER_BOTTOM`, `STATUS_TOP`).
* Typing: `test/e2e/pyrightconfig.json` selects strict mode. Check with
  `uvx --with numpy --with rich --with psutil pyright -p test/e2e`. Every scenario is `def f(t: T) -> None`,
  registered with the typed `@scenario(name, group)` decorator.
* Output: `<build>/e2e-artifacts/{index.html,results.json,summary.txt,e2e-timings.json,e2e.mp4,e2e.gif,shots/,work/,sessions/}`
  (`sessions/` holds per-session `cage.log` and worker logs).
* Status: PASS / FAIL (an application behaviour check failed) / ERROR (harness or infrastructure problem) / FLAKY.
* Code: `scripts/e2e/e2e.py` (entry, also the session worker via `--worker`), `test/e2e/runner/` (`cli`, `sched`,
  `policy`, `ui`, `report`, `worker`), `test/e2e/e2elib.py` + `scenarios_*.py`.
