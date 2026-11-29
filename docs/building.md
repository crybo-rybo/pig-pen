# Building Pig Pen

## Prerequisites

| Requirement | Notes |
|---|---|
| CMake 3.31+ | Presets use schema version 6. |
| Ninja | Used as the preset generator. |
| GCC 16.2+ | Needed for C++26 P2996/P3394 reflection (`-std=c++26 -freflection`). GCC 16.1 has reflection bugs, and 16.0.x builds are development snapshots. |
| Python 3 | Needed when tests are enabled (runs the CLI integration and signal tests). |
| `libcurl` | Linked by Scry's HTTP transport. |
| OpenGL 3.2+ | Only needed for the GUI target (SDL3 creates the platform context). |

CMake automatically fetches all other dependencies at pinned versions (see
`cmake/dependencies.cmake` and `cmake/testing.cmake`):
[Scry](https://github.com/crybo-rybo/scry) (which pulls in
[Scrydantic](https://github.com/crybo-rybo/scrydantic)), SDL3, Dear ImGui, and
(for tests) Catch2 and `nlohmann/json`. The first configure clones them, so it
needs network access and takes a few minutes. Subsequent configures reuse
`build/<preset>/_deps`.

### Arch Linux

```sh
sudo pacman -S --needed gcc cmake ninja python curl libgl mesa libx11 libxcursor libxext libxfixes libxi libxinerama libxkbcommon libxrandr libxrender libxss libxtst wayland wayland-protocols
```

### Debian trixie / `gcc:16.2.0` container

GitHub Actions builds inside the official `gcc:16.2.0` image (Debian trixie).
The Ubuntu toolchain PPA only ships GCC 16 development snapshots, which Scry
rejects. Inside `gcc:16.2.0` (or Debian trixie with GCC 16.2):

```sh
apt-get update
apt-get install -y --no-install-recommends \
  cmake ninja-build pkg-config python3 \
  libcurl4-openssl-dev libgl1-mesa-dev \
  libx11-dev libxcursor-dev libxext-dev libxfixes-dev \
  libxi-dev libxinerama-dev libxkbcommon-dev libxrandr-dev \
  libxrender-dev libxss-dev libxtst-dev \
  libwayland-dev wayland-protocols
```

## macOS

macOS builds use two compilers:

- **Homebrew GCC 16** compiles the C++23 and C++26 code.
- **Apple Clang** compiles SDL3's C and Objective-C platform code.

CMake handles the boundary between targets. Set both compilers on the first
configure:

```sh
brew install gcc cmake ninja just
CC=/usr/bin/cc CXX=g++-16 cmake --preset dev --fresh
cmake --build --preset dev
ctest --preset dev
```

SDL3 hides Cocoa behind its C API, so GCC never has to parse Apple framework
headers when building the ImGui backend or app. The GUI currently renders via
macOS's deprecated OpenGL implementation; the build suppresses that SDK
deprecation warning for now. macOS is tested locally and isn't currently part
of hosted CI.

## Presets

```sh
cmake --preset dev            # Debug, GUI + tests, warnings as errors
cmake --build --preset dev
```

- `dev`: Debug build with GUI, tests, and `-Werror`.
- `release`: same as `dev`, with `CMAKE_BUILD_TYPE=Release`.
- `headless`: Debug build with `PIGPEN_BUILD_GUI=OFF` (no SDL3, ImGui, or OpenGL).

Each preset writes to `build/<preset>/` and exports `compile_commands.json`.
Binaries built in `build/<preset>/`:

- `pig-pen` — Dear ImGui desktop app (omitted in `headless`)
- `pig-pen-headless` — CLI runner
- `pigpen_tests` — main Catch2 test binary
- `pigpen_reflection_tests` — isolated Catch2 binary for reflection tests

## `justfile` recipes

Every `just` recipe configures first, so `just run` works from a fresh checkout.
The first positional argument is always the preset name; any extra arguments are
forwarded to the binary.

```sh
just build                        # configure + build dev
just build release
just test                         # build + ctest on dev
just run dev --model YOUR_MODEL   # build + launch the GUI and auto-start
just run-headless dev --model YOUR_MODEL --turns 4 --seed 42
just ci                           # format + lint + dev/release/headless builds and tests
```

> **Watch out:** `run` and `run-headless` expect the preset **first**. Running
> `just run-headless --model YOUR_MODEL` treats `--model` as the preset name.

## CMake options

| Option | Default | Effect |
|---|---|---|
| `PIGPEN_BUILD_GUI` | `ON` | Build `pig-pen`. Turn `OFF` to drop SDL3, ImGui, and OpenGL. |
| `PIGPEN_BUILD_TESTS` | `ON` | Build both Catch2 test binaries and register CTest cases. |
| `PIGPEN_WARNINGS_AS_ERRORS` | `ON` | Enable `-Werror` for Pig Pen sources only. |
| `PIGPEN_SCRY_SOURCE` | *(empty)* | Deprecated alias for a local Scry checkout (kept for compatibility). |

Presets set the first three options explicitly and reset them if you re-run a
preset later.

Only `pigpen_agent` compiles with C++26 reflection; everything else builds as
C++23 (see [Architecture](architecture.md#build-layout)). Because `pigpen_agent`
and Scry require GCC 16.2+, configure rejects non-GNU compilers and older GCC
versions, and Scry probes for the exact P2996/P3394 reflection features it uses.

Pig Pen compiles its own sources with `-Wall -Wextra -Wpedantic -Wconversion -Wshadow`.
Fetched dependencies are included as `SYSTEM` so they keep their own warning
settings.

To build only the CLI without a GUI toolchain:

```sh
cmake --preset headless
cmake --build --preset headless
```

## Using a local Scry checkout

Point CMake's standard `FetchContent` override at your local checkout (no
Pig Pen-specific option needed):

```sh
cmake --preset dev \
  -DFETCHCONTENT_SOURCE_DIR_SCRY=/absolute/path/to/scry
```

Use an absolute path (CMake warns on relative `FETCHCONTENT_SOURCE_DIR_*`
paths). Configure fails if the checkout doesn't export `scry::scry` or fails
Scry's GCC 16.2 capability probe.

The deprecated `PIGPEN_SCRY_SOURCE` option still works as an alias (relative
paths resolve from the project root) and prints a deprecation warning. Overrides
stick in the preset's CMake cache; delete `build/dev/` to go back to the pinned
commit.

## Troubleshooting

- **First configure hangs or fails:** Configure clones dependencies over git.
  Check network/proxy settings (`GIT_PROGRESS` output shows clone progress).
- **SDL3 can't find a Linux display backend:** Install the X11 and/or Wayland
  dev headers from the package list above, delete `build/dev/`, and reconfigure
  so SDL3 re-runs feature detection.
- **Stale dependency after changing a tag or local override:** `FetchContent`
  caches sources in `build/<preset>/_deps`. Remove `_deps` (or the whole build
  directory) and reconfigure.
- **CMake still picks an older compiler after installing GCC 16.2:** CMake
  caches the compiler per build directory. Use a fresh directory or run
  `cmake --preset dev --fresh -DCMAKE_CXX_COMPILER=g++-16`.
