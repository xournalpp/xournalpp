cmake_minimum_required(VERSION 3.12)
cmake_policy(VERSION 3.12)
# Avoid warning about DOWNLOAD_EXTRACT_TIMESTAMP in CMake 3.24 and up
if (POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

# For Windows: Prevent overriding the parent project's compiler/linker settings
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)

# Prevent GoogleTest from being installed with xournalpp
# This is not strictly necessary as add_subdirectory is called on ./test with
# EXCLUDE_FROM_ALL, but better safe than sorry
option(INSTALL_GTEST "Enable installation of googletest." OFF)

# Explicit flag to enable gtest download
option(DOWNLOAD_GTEST "Force download of googletest." OFF)

if (${DOWNLOAD_GTEST})
  message(STATUS "Downloading gtest...")
  # Download and build GoogleTest
  include(FetchContent)
  FetchContent_Declare(
      googletest
      URL https://github.com/google/googletest/archive/refs/tags/v1.16.0.zip
  )
  # Prevent reloading if already downloaed
  set(FETCHCONTENT_UPDATES_DISCONNECTED ON)
  FetchContent_MakeAvailable(googletest)
else ()
  # Use system GoogleTest
  find_package(GTest)
  if (NOT ${GTEST_FOUND})
    message(FATAL_ERROR
      "googletest not found. If you would like to download it automatically, add\n"
      "    -DDOWNLOAD_GTEST=on\n"
      "to the cmake command."
    )
  endif ()
endif ()

# Load configure file including constants and helper Macros
configure_file (
    config-test.h.in
    config-test.h
    ESCAPE_QUOTES @ONLY
)

###############################################################################
# Define test-units
###############################################################################

# Get all unit test source files
file (GLOB_RECURSE test-units-sources
  unit_tests/*.cpp
  main.cpp
)
# Redirects XDG_*_HOME to a temporary directory so that running the binary directly never touches the real user config
set(test-xdg-isolation-source "${CMAKE_CURRENT_SOURCE_DIR}/xdg_isolation.cpp")
list(APPEND test-units-sources "${test-xdg-isolation-source}")

# Define test-units target
add_executable (test-units EXCLUDE_FROM_ALL ${test-units-sources})
target_link_libraries (test-units xoj::core xoj::util gtest)
target_compile_features(test-units PRIVATE cxx_std_20)
target_include_directories(test-units PRIVATE "${PROJECT_BINARY_DIR}/test" "${PROJECT_SOURCE_DIR}/src")

###############################################################################
# Define test-gtk-integration
###############################################################################

# Get all test-gtk test source files
file (GLOB_RECURSE test-gtk-sources
        gtk_tests/*.cpp
        )
list(APPEND test-gtk-sources "${test-xdg-isolation-source}")

# Define test-gtk-integration target
add_executable (test-gtk-integration EXCLUDE_FROM_ALL ${test-gtk-sources})
target_link_libraries (test-gtk-integration xoj::core xoj::util gtest_main gtest)
target_compile_features(test-gtk-integration PRIVATE cxx_std_20)
target_include_directories(test-gtk-integration PRIVATE "${PROJECT_BINARY_DIR}/test")

###############################################################################
# Discover and Register Tests
###############################################################################
# MacOs needs a bit longer to find the tests on azure
# Hence, set the timeout to 30s (default 5s)
include(GoogleTest)
# Tests create a real Control, which loads and saves settings.xml: never let them touch the user's own config.
# xdg_isolation.cpp does the same for binaries that are run directly (without ctest); ctest's own variables stay as a fallback.
set(TEST_XDG_ROOT "${CMAKE_CURRENT_BINARY_DIR}/test-xdg")
file(MAKE_DIRECTORY "${TEST_XDG_ROOT}/config" "${TEST_XDG_ROOT}/data" "${TEST_XDG_ROOT}/cache")
list(APPEND TEST_ENV_VARS
        "XDG_CONFIG_HOME=${TEST_XDG_ROOT}/config"
        "XDG_DATA_HOME=${TEST_XDG_ROOT}/data"
        "XDG_CACHE_HOME=${TEST_XDG_ROOT}/cache")
# gtest_discover_tests forwards PROPERTIES through a generated script: keep the list separators escaped.
string(REPLACE ";" "\\;" TEST_ENV_VARS "${TEST_ENV_VARS}")
gtest_discover_tests(test-units
  DISCOVERY_TIMEOUT 30
  PROPERTIES
    ENVIRONMENT "${TEST_ENV_VARS}"
  $<$<NOT:$<STREQUAL:${TEST_GDK_PIXBUF_LOADER_CACHE},"">>:
    DEPENDS create-gdk-pixbuf-loader-cache>
)
gtest_discover_tests(test-gtk-integration
        DISCOVERY_TIMEOUT 30
        PROPERTIES
        ENVIRONMENT "${TEST_ENV_VARS}"
        $<$<NOT:$<STREQUAL:${TEST_GDK_PIXBUF_LOADER_CACHE},"">>:
        DEPENDS create-gdk-pixbuf-loader-cache>
)

###############################################################################
# Define benchmarks: gtest-like app with benchmark units - not added to CTest or the `test` target
###############################################################################

file (GLOB_RECURSE benchmarks-sources benchmarks/*.cpp)
add_executable (benchmarks EXCLUDE_FROM_ALL ${benchmarks-sources})
target_link_libraries (benchmarks xoj::core xoj::util gtest_main gtest)
target_include_directories(benchmarks PRIVATE "${PROJECT_BINARY_DIR}/test")
target_compile_options(benchmarks PRIVATE "-O2") # Always optimize for benchmarks

###############################################################################
# Interactive end-to-end suite (real GTK4 input through a headless wlroots compositor)
# Not part of the default `ctest` run: it is slow and needs cage, grim, ffmpeg, gdbus, wayland-scanner.
# Enable with -DENABLE_E2E=ON and run with `ctest --test-dir <build> -L e2e --output-on-failure`.
###############################################################################
option(ENABLE_E2E "Register the interactive end-to-end suite as ctest label 'e2e'" OFF)
if (ENABLE_E2E)
  add_subdirectory(e2e)
endif ()
