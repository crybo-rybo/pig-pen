# Building Pig Pen

## Prerequisites

| Requirement | Notes |
|---|---|
| CMake 3.31+ | Presets use schema version 6. |
| Ninja | Used as the preset generator. |
| GCC 16.2+ | Needed for C++26 P2996/P3394 reflection (`-std=c++26 -freflection`). GCC 16.1 has reflection bugs, and 16.0.x builds are development snapshots. |
| Python 3 | Needed when tests are enabled (runs the CLI integration and signal tests). |
| `libcurl` 7.84+ | Linked by harnesscpp's HTTP transport. |

CMake automatically fetches all other dependencies at pinned versions (see
`cmake/dependencies.cmake` and `cmake/testing.cmake`):
[harnesscpp v0.13.0](https://github.com/crybo-rybo/harnesscpp/tree/v0.13.0)
(which uses an installed [schemacpp](https://github.com/crybo-rybo/schemacpp)
package if compatible, otherwise fetching v0.10.0),
[FTXUI](https://github.com/ArthurSonzogni/FTXUI) (when `PIGPEN_BUILD_TUI=ON`),
and (for tests) Catch2 and `nlohmann/json`. The first configure clones them, so
it needs network access. Subsequent configures reuse `build/<preset>/_deps`.

### Arch Linux

```sh
sudo pacman -S --needed gcc cmake ninja python curl
```

### Debian trixie / `gcc:16.2.0` container

GitHub Actions builds inside the official `gcc:16.2.0` image (Debian trixie).
The Ubuntu toolchain PPA only ships GCC 16 development snapshots, which harnesscpp
rejects. Inside `gcc:16.2.0` (or Debian trixie with GCC 16.2):

```sh
apt-get update
apt-get install -y --no-install-recommends \
  cmake ninja-build pkg-config python3 libcurl4-openssl-dev
```

## macOS

Use Homebrew GCC 16 for C++23 and C++26:

```sh
brew install gcc cmake ninja just
CC=gcc-16 CXX=g++-16 cmake --preset dev --fresh
cmake --build --preset dev
ctest --preset dev
```

macOS is tested locally and isn't currently part of hosted CI.

## Presets

```sh
cmake --preset dev            # Debug, tests, warnings as errors
cmake --build --preset dev
```

- `dev`: Debug build with TUI, tests, and `-Werror`.
- `release`: same as `dev`, with `CMAKE_BUILD_TYPE=Release`.
- `headless`: Debug build with `PIGPEN_BUILD_TUI=OFF` (skips FTXUI completely).

Each preset writes to `build/<preset>/` and exports `compile_commands.json`.
Binaries built in `build/<preset>/`:

- `pig-pen` — interactive FTXUI terminal UI (omitted in `headless`)
- `pig-pen-headless` — CLI runner
- `pigpen_tests` — main Catch2 test binary
- `pigpen_reflection_tests` — isolated Catch2 binary for reflection tests

## `justfile` recipes

Every `just` recipe configures first, so `just run` and `just run-headless`
work from a fresh checkout. The first positional argument is always the preset
name; any extra arguments are forwarded to the binary.

```sh
just build                        # configure + build dev
just build release
just build headless               # headless-only (no FTXUI)
just test                         # build + ctest on dev
just run dev --model YOUR_MODEL --turns 20 --seed 42 --input "look north"
just run-headless dev --model YOUR_MODEL --turns 4 --seed 42
just ci                           # format + lint + dev/release/headless builds and tests
```

> **Watch out:** `run` and `run-headless` expect the preset **first**. Running
> `just run --model YOUR_MODEL` treats `--model` as the preset name.

## CMake options

| Option | Default | Effect |
|---|---|---|
| `PIGPEN_BUILD_TUI` | `ON` | Fetch FTXUI and build `pigpen_tui` + `pig-pen` (and TUI unit tests). |
| `PIGPEN_BUILD_TESTS` | `ON` | Build both Catch2 test binaries and register CTest cases. |
| `PIGPEN_WARNINGS_AS_ERRORS` | `ON` | Enable `-Werror` for Pig Pen sources only. |
| `FETCHCONTENT_SOURCE_DIR_HARNESSCPP` | *(empty)* | Use a local harnesscpp checkout. |

All presets enable tests and warnings as errors. The `headless` preset also
disables the TUI. Disable both `PIGPEN_BUILD_TUI` and `PIGPEN_BUILD_TESTS`
for a minimal build that skips the presentation libraries.

Only `pigpen_agent` compiles with C++26 reflection; everything else builds as
C++23 (see [Architecture](architecture.md#build-layout)). Because `pigpen_agent`
and harnesscpp require GCC 16.2+, configure rejects non-GNU compilers and older GCC
versions.

Pig Pen compiles its own sources with `-Wall -Wextra -Wpedantic -Wconversion -Wshadow`.
Fetched dependencies are included as `SYSTEM` so they keep their own warning
settings.

## Using a local harnesscpp checkout

Point CMake's standard `FetchContent` override at your local checkout (no
Pig Pen-specific option needed):

```sh
cmake --preset dev \
  -DFETCHCONTENT_SOURCE_DIR_HARNESSCPP=/absolute/path/to/harnesscpp
```

Use an absolute path (CMake warns on relative `FETCHCONTENT_SOURCE_DIR_*`
paths). The checkout must export `harnesscpp::harnesscpp`.

The old `FETCHCONTENT_SOURCE_DIR_SCRY` and `PIGPEN_SCRY_SOURCE` overrides
still work with a harnesscpp checkout and print a deprecation warning.
Relative paths for these aliases resolve from the project root. Conflicting
overrides fail configuration. Run `cmake --preset dev --fresh` without an
override to return to the pinned release.

## Troubleshooting

- **First configure hangs or fails:** Configure clones dependencies over git.
  Check network/proxy settings (`GIT_PROGRESS` output shows clone progress).
- **Stale dependency after changing a tag or local override:** `FetchContent`
  caches sources in `build/<preset>/_deps`. Remove `_deps` (or the whole build
  directory) and reconfigure.
- **CMake still picks an older compiler after installing GCC 16.2:** CMake
  caches the compiler per build directory. Use a fresh directory or run
  `cmake --preset dev --fresh -DCMAKE_CXX_COMPILER=g++-16`.
