# Linux Build

## Introduction

Xournal++ is programmed with C++20.
Therefore it is required to install a compiler implementing those features.
We recommend using at least GCC 11 or Clang 15.

Please file an issue or create a pull request if you require more precise dependencies.

Lua is needed for plugins; if it is missing, the plugins will be disabled.

### Dependencies

See [CMakeLists.txt](../CMakeLists.txt) for exact version checks enforced at configure time.

| Component | Package / Version | Required? | CMake Toggle | Notes |
| --- | --- | --- | --- | --- |
| Compiler / Build | GCC 11+ or Clang 15+ (C++20), CMake `>= 3.18`, `ninja`, `pkg-config`, `gettext` | Yes | — | `ninja` is required because `cpptrace` uses C++20 modules |
| Core & UI | `glib-2.0 >= 2.74.0`, `gtk4 >= 4.10.0`, `gtk4-unix-print >= 4.10.0`, `libadwaita-1 >= 1.4.0` | Yes | — | `gtk4-unix-print` is checked on Linux/BSD |
| PDF / XML / SVG / Zip | `poppler-glib >= 0.41.0`, `libxml-2.0 >= 2.0.0`, `libzip >= 1.0.1`, `librsvg-2.0 >= 2.46`, `zlib`, `cairo` | Yes | — | `xournalpp-thumbnailer` uses only `glib-2.0`, `libzip`, `librsvg-2.0`, `cairo`, `zlib` |
| X11 Tablet Input | `libXi`, `libXext` (`X11`) | Recommended | `-DENABLE_X11=ON/OFF` | Checked by `find_package(X11)` |
| TeX Editor Highlighting | `gtksourceview-5 >= 5.0.0` | Optional | `-DENABLE_GTK_SOURCEVIEW=ON` | Default `ON` |
| Audio Notes | `portaudiocpp >= 12`, `libsndfile >= 1.0.25` | Optional | `-DENABLE_AUDIO=ON` | Default `ON` |
| PDF Export (QPDF) | `libqpdf >= 10.6.0` | Optional | `-DENABLE_QPDF=ON` | Default `ON` |
| Plugins | Lua (`lua`) | Optional | `-DENABLE_PLUGINS=ON` | Default `ON`; disable if Lua is absent |
| LaTeX Formula Tool | `pdflatex` + `standalone.cls` (`texlive-latexextra` / `texlive-latex-extra`) | Runtime optional | — | Needed at runtime for in-app LaTeX formulas |
| Release LTO | Compiler/linker IPO | Optional | `-DENABLE_LTO=ON` | Default `OFF` for faster incremental dev builds |
| Tests / E2E | GoogleTest (`-DENABLE_GTEST=ON`); E2E (`-DENABLE_E2E=ON`): `cage`, `grim`, `ffmpeg`, `dbus-daemon`, `wayland-scanner`, `wayland-client`, `xkbcommon`, `poppler` CLI, `uv` | Optional | `-DENABLE_GTEST=ON`, `-DENABLE_E2E=ON` | See [test/e2e/README.md](../test/e2e/README.md) |

### Install Dependencies

The minimum required CMake version is `3.18`. Also, `ninja` must be installed (`cpptrace` uses C++20 modules, which are not supported by the Unix Makefiles generator).

#### For Arch Linux / CachyOS:
```sh
sudo pacman -S cmake ninja base-devel gtk4 libadwaita libxml2 portaudio libsndfile \
  poppler-glib libzip librsvg lua gtksourceview5 help2man qpdf

# Optional: LaTeX formula support + interactive Wayland E2E test suite
sudo pacman -S texlive-bin texlive-latexextra \
  cage grim ffmpeg dbus wayland wayland-protocols libxkbcommon poppler uv
```

#### For Fedora:
```sh
sudo dnf install gcc-c++ cmake ninja-build gtk4-devel libadwaita-devel libxml2-devel \
  portaudio-devel libsndfile-devel poppler-glib-devel gettext libzip-devel \
  librsvg2-devel lua-devel gtksourceview5-devel help2man qpdf-devel

# Optional: LaTeX formula support + interactive Wayland E2E test suite
sudo dnf install texlive-scheme-basic 'tex(standalone.cls)' \
  cage grim ffmpeg wayland-devel libxkbcommon-devel poppler-utils
```

#### For CentOS/RHEL:
```sh
sudo dnf install gcc-c++ cmake ninja-build gtk4-devel libadwaita-devel libxml2-devel \
  portaudio-devel libsndfile-devel poppler-glib-devel texlive-scheme-basic 'tex(standalone.cls)' \
  gettext libzip-devel librsvg2-devel gtksourceview5-devel qpdf-devel
```

#### For Ubuntu 24.04+ / Debian (trixie/sid):
```sh
sudo apt-get install cmake ninja-build build-essential libgtk-4-dev libadwaita-1-dev \
  libpoppler-glib-dev portaudio19-dev libsndfile-dev libxml2-dev liblua5.4-dev \
  libzip-dev librsvg2-dev gettext libgtksourceview-5-dev help2man libqpdf-dev

# Optional: LaTeX formula support + interactive Wayland E2E test suite
sudo apt-get install texlive-latex-base texlive-latex-extra \
  cage grim ffmpeg wayland-scanner libwayland-dev libxkbcommon-dev poppler-utils
```

#### For openSUSE Tumbleweed:
```sh
sudo zypper install gcc-c++ cmake ninja gtk4-devel libadwaita-devel portaudio-devel \
  libsndfile-devel libxml2-devel libpoppler-glib-devel libzip-devel librsvg-devel \
  lua-devel gtksourceview5-devel lsb-release help2man qpdf-devel

# Optional: LaTeX formula support
sudo zypper install texlive-latex texlive-standalone
```

#### For Solus:
```sh
sudo eopkg it -c system.devel
sudo eopkg it cmake ninja libgtk-4-devel libadwaita-devel libxml2-devel poppler-devel \
  libzip-devel portaudio-devel libsndfile-devel alsa-lib-devel lua-devel \
  librsvg-devel gettext libgtksourceview5-devel qpdf-devel
```

## Building and Testing

See [Compile.md](./Compile.md)

## Building Documentation

The code documentation is generated using Doxygen. Both Doxygen and graphviz must be
installed. For example, with apt:

```sh
sudo apt install doxygen graphviz
```

Then, execute `doxygen` in the root directory of the repository. The documentation
can be found in `doc/html` and `doc/latex`. Launch a server hosting the files with
`python3 -m http.server 8000` and visit the URL that the command shows.

## Packaging and Installation

### `.deb` packages

```sh
cmake .. -DCPACK_GENERATOR="DEB" -G Ninja
cmake --build . --target package
```

### `.rpm` packages

TODO

### AppImage

The quickest way to generate an AppImage is to first generate the `.tar.gz`
package and then use that with the `linux-setup/build_appimage.sh`
script.

```sh
cmake .. -DCPACK_GENERATOR="TGZ" -G Ninja
cmake --build . --target package
../linux-setup/build_appimage.sh
```

The `build_appimage.sh` script will automatically download LinuxDeploy, copy the
`.tar.gz` files and required libraries and resources into a `appimage_staging`
directory, and run LinuxDeploy on the prepared app dir.

By default, the `build_appimage.sh` script will copy the Adwaita GTK theme and
the Adwaita icon theme into the AppImage.

### Flatpak

The Flatpak manifest for Xournal++ is located at
https://github.com/flathub/com.github.xournalpp.xournalpp, which should be
cloned into a separate directory before building.

```sh
git clone https://github.com/flathub/com.github.xournalpp.xournalpp xournalpp-flatpak
cd xournalpp-flatpak
```

By default, the Flatpak manifest will build the latest stable version of
Xournal++. You can change the built version to a specific commit by editing the
commit information of the manifest to the desired commit (also specify tags if
building a stable version):

```diff
   - name: xournalpp
     buildsystem: cmake-ninja
     sources:
       - type: git
         url: https://github.com/xournalpp/xournalpp
-        commit: 14e9012b94e005112387dbb7d2ed59274d542885
-        tag: 1.0.10
+        commit: a911a3911df7c588c23997a29ad6a2e8d48b4aea
+        tag: 1.0.15
```

You can also build your local clone of Xournal++ by changing the source type to
`dir` and specifying the path to the clone.

### Installation from source

__We highly discourage installation from source__, as it may lead to issues when
upgrading to newer versions later on. Please think about creating a native
package, an AppImage or Flatpak instead. Instructions are above.

If you don't want to make a package, you can install Xournal++ into your user
folder (or any other folder) by specifying `--prefix` or `CMAKE_INSTALL_PREFIX`:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
cmake --install build --prefix "$HOME/.local"
```

Common CMake options:
- `-DENABLE_AUDIO=OFF` / `-DENABLE_QPDF=OFF` / `-DENABLE_PLUGINS=OFF` / `-DENABLE_GTK_SOURCEVIEW=OFF` to drop optional dependencies.
- `-DENABLE_LTO=ON` to enable compiler Link-Time Optimization (IPO) for release builds (`OFF` by default).
- `-DENABLE_GTEST=ON` and/or `-DENABLE_E2E=ON` to enable the unit/GTK4 integration tests and interactive Wayland E2E runner.

If you want to install Xournal++ system-wide directly from the build directory, run

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build
sudo cmake --install build
```
