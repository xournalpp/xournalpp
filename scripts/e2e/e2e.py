#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.11"
# dependencies = ["numpy", "rich", "psutil"]
# ///
"""Interactive end-to-end suite for Xournal++ (GTK4).

    uv run scripts/e2e/e2e.py <build-dir> [scenario-filter] [options]

Runs real pointer/keyboard input through private headless `cage` compositors (one per parallel session) against the
built `xournalpp` and checks the saved documents / screenshots. See test/e2e/README.md for the options, the
scheduling and the artifact layout. The same file doubles as the session worker (`--worker`, started by the scheduler).
"""
import sys
from pathlib import Path

ENTRY = Path(__file__).resolve()
E2E_DIR = ENTRY.parents[2] / "test" / "e2e"
sys.path.insert(0, str(E2E_DIR))


def main() -> None:
    try:
        if "--worker" in sys.argv[1:]:
            from runner import worker
            sys.exit(worker.main(sys.argv[1:], E2E_DIR))
        from runner import cli
        cli.main(sys.argv[1:], ENTRY, E2E_DIR)
    except ImportError as e:
        print(f"e2e: missing Python dependency ({e}); run via `uv run scripts/e2e/e2e.py` or install numpy, rich, psutil",
              file=sys.stderr)
        sys.exit(77)


if __name__ == "__main__":
    main()
