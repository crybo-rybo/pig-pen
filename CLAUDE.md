# CLAUDE.md

Guidance for working with code in this repository.

Pig Pen drops a locally hosted LLM into a deterministic 10×10 grid world where
it can only perceive and act through three tools (`look`, `move`, `eat`),
registered via [harnesscpp](https://github.com/crybo-rybo/harnesscpp). Both the interactive
FTXUI terminal UI (`pig-pen`) and the headless CLI (`pig-pen-headless`) drive
the same world, prompts, tools, episode runner, and JSONL logger.

Detailed reference docs live in `docs/`—check them before re-deriving details:

- `building.md`: prerequisites, presets, CMake options, and local harnesscpp override
- `testing.md`: test suite breakdown and manual smoke testing with a real model
- `world.md`: grid rules, tool schemas, call budget, and round limit
- `prompts.md`: prompt files, placeholders, and assembly order
- `logs.md`: JSONL record format
- `running.md`: CLI flags and exit codes
- `architecture.md`: layers and ownership

## Build and test

Requires GCC 16.2+ (C++26 reflection) and CMake 3.31+. The first configure
clones pinned dependencies and needs network access.

```sh
just build                 # cmake --preset dev + build (Debug)
just test                  # build, then ctest --preset dev
just build release         # Release preset
just build headless        # Headless-only preset (PIGPEN_BUILD_TUI=OFF)
just run dev --model NAME --turns 20 --seed 42
just run-headless dev --model NAME --turns 4 --seed 42
just ci                    # all GitHub PR checks: fmt-check + lint + dev/release/headless builds & tests
just fmt                   # clang-format C++ + ruff format Python tests
just fmt-check             # CI format check
just lint                  # ruff check Python tests
```

> **Note:** `run` and `run-headless` take the preset as the **first** positional
> argument. Running `just run --model X` treats `--model` as the preset name.

Run individual tests:

```sh
ctest --preset dev -R world                        # by CTest name
./build/dev/pigpen_tests --list-tests              # Catch2 binary directly
./build/dev/pigpen_tests "[determinism]"           # by Catch2 tag
./build/dev/pigpen_reflection_tests --list-tests   # reflection-isolated binary
```

Tests require no model server or external network access (HTTP tests bind to
loopback). Warnings are errors only for Pig Pen code. `.github/workflows/ci.yml`
pins `clang-format` 22.1.8 (match the major version locally). `.clang-tidy` is
advisory and only covers C++23 TUs (`src/world`, `src/core`, `src/ui`), since
clang can't parse `-freflection` TUs in `src/agent`.

Conventions the formatter can't enforce:

- Quote project includes rooted at `src/` (`"core/config.hpp"`, never
  `"config.hpp"`).
- `snake_case` file names; test files end with `_tests`.
- `CamelCase` for types; interfaces start with `I`.
- `snake_case` for functions, variables, constants, and enumerators.
- Trailing underscore on private member names.
- No `using namespace` outside function or TU scope.

## Architecture invariants

See `docs/architecture.md` for layer details (`src/world`, `src/core`,
`src/agent`, `src/ui`, `src/app`). `Session` is the reset unit—there is no
partial reset.

Preserve these invariants:

- **C++26 reflection is the tool boundary, confined to `pigpen_agent`.**
  - Annotated arguments in `tool_contract.hpp` and plain response structs in
    `core/tool_responses.hpp` form the model contract. schemacpp derives
    JSON Schemas at compile time and owns all encode/decode logic.
  - Adding or renaming an enum value updates the schema, decoder, and encoder
    from that single declaration.
  - `WorldTools` never touches JSON; protocol failures (unknown tool,
    undecodable arguments) stay in harnesscpp and never reach `WorldTools`.
  - Everything else is C++23: `pigpen_world`, `pigpen_core` (`src/core`,
    namespace `pigpen::core`), `pigpen_ui`, `pigpen_tui`, `pig-pen`,
    `pig-pen-headless`, and `pigpen_tests`.
  - `pigpen_agent` links harnesscpp and enables C++26 privately so neither propagates
    to dependents. `pigpen_core` never links harnesscpp (`<harnesscpp/...>` won't compile
    there).
  - Put code in `src/agent` only when reflection replaces hand-written
    shape/codec boilerplate, and keep public `src/agent` headers
    C++23-parseable.
- **Callbacks run on the pump thread.** harnesscpp owns its I/O worker; front ends
  drive `Session::pump()` from their own loop (`ftxui::Loop` with ~16 ms idle
  sleep in `pig-pen`, 1 ms idle sleep in `pig-pen-headless`). Cancellation is
  cooperative: episodes finish only when the terminal callback arrives,
  guaranteeing the JSONL footer is written even on `q`/`Ctrl+C`/`SIGINT`/
  `SIGTERM` or timeout.
- **Two test seams:** `ITurnTransport` lets a scripted transport drive
  `EpisodeRunner`, and `WorldTools` works directly on world values and plain
  response types. Keep new agent-layer code testable through one of these seams.
- **Lifetime & ownership:** The standalone tool registry shares ownership of
  the world bindings, `World` outlives the harness, and transport destruction
  cancels and disconnects delivery.
- **Budget & round limits:** harnesscpp enforces admission, the 4-request per-turn
  call budget (invalid calls count too; once it is spent, harnesscpp sends
  `tool_choice: "none"`), and `ToolRoundLimitPolicy::complete`
  (preserving history). `WorldTools` owns only world semantics and visibility;
  exact activity payloads come from `on_tool_call`.
- **Sampling seed:** `Config::sampling_seed` maps to harnesscpp's
  `SamplingConfig::seed`, is sent as OpenAI-compatible `seed` only when set, is
  independent of world `seed`, is 32-bit limited by harnesscpp, and is provider
  best-effort only.
- **Scenario flags:** `--hidden-values`, `--no-reward-feedback`, and
  `--opaque-look` only change what the model is told; the world, score, and log
  always record ground truth.
