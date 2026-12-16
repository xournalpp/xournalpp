# Interactive end-to-end suite. See test/e2e/README.md (entry point: scripts/e2e/e2e.py, shim: scripts/e2e/run-e2e.sh).
#
# The runner compiles its own input-injection helper (test/e2e/xopp-inject.c), drives a private headless `cage`
# compositor, injects real pointer/keyboard events via zwlr_virtual_pointer_v1 / zwp_virtual_keyboard_v1 and asserts on
# saved .xopp files and compositor screenshots. Exit code 77 (missing tools/modules) is reported as SKIPPED by ctest.
# The shim runs `uv run scripts/e2e/e2e.py` when uv exists, else python3 (which then needs numpy, rich and psutil).
find_package(Python3 COMPONENTS Interpreter)
find_program(UV_EXECUTABLE uv)

if (Python3_FOUND OR UV_EXECUTABLE)
  # Any failing scenario (an application bug) or harness ERROR fails this ctest entry. Append --allow-fail to the
  # command to tolerate FAILs and only fail on harness ERRORs.
  add_test(NAME e2e-interactive
    COMMAND ${PROJECT_SOURCE_DIR}/scripts/e2e/run-e2e.sh ${PROJECT_BINARY_DIR} "")
  set_tests_properties(e2e-interactive PROPERTIES
    LABELS e2e
    TIMEOUT 3600
    SKIP_RETURN_CODE 77)
endif ()
