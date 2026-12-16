# Compilation and Testing

This file contains platform-independent instructions for compiling and developing locally. For instructions on how to create platform-specific packages, or instructions on preliminary steps for building Xournal++, please see these platform-specific instructions:

- [LinuxBuild.md](./LinuxBuild.md)
- [MacBuild.md](./MacBuild.md)
- [WindowsBuild.md](./WindowsBuild.md)

## Get sources

```sh
git clone http://github.com/xournalpp/xournalpp
cd xournalpp
```

## Compile
For local development or user installation:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
cmake --install build --prefix "$HOME/.local"
```

- Pass `-DENABLE_LTO=ON` to enable Link-Time Optimization (IPO) for release builds (`OFF` by default).
- Use `cmake-gui` if you prefer configuring CMake options graphically.

## Run

```sh
~/.local/bin/xournalpp
```

*(Note: running `build/xournalpp` directly from the build tree also stages local runtime resources; installing ensures `.desktop` icons, locales, and `xournalpp-thumbnailer` are placed under `$CMAKE_INSTALL_PREFIX`.)*

## Test

Unit and GTK4 integration tests are enabled via `-DENABLE_GTEST=ON` (requires system `googletest` or `-DDOWNLOAD_GTEST=ON`). Interactive Wayland E2E tests are enabled via `-DENABLE_E2E=ON` (see [test/e2e/README.md](../test/e2e/README.md)):

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DENABLE_GTEST=ON -DENABLE_E2E=ON

# Build and run unit + live GTK4 integration tests (cage gives isolated Wayland runs)
cmake --build build --target xournalpp xournalpp-wrapper test-units test-gtk-integration
cage -- ctest --test-dir build --output-on-failure -E e2e

# Run the interactive Wayland E2E suite
scripts/e2e/run-e2e.sh build
```
