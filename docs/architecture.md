# Architecture

Pig Pen is a C++23 application organized into four layers and two thin entry
points (`pig-pen` FTXUI TUI and `pig-pen-headless` CLI). Only `src/agent` uses
C++26 reflection, and it is the only layer that depends on harnesscpp. That
separation lets almost everything be tested without a model server.

```
src/app/tui_main.cpp        (FTXUI loop, signals) ──► ui::TuiApp (pigpen_tui)
src/app/headless_main.cpp   (signals, stdout)                   │
        │                                                       │
        └───────────────────────┬───────────────────────────────┘
                                ▼
                          agent::Session
                                ├── core::EpisodeRunner   turn loop, play/pause/stop
                                ├── HarnessTurnTransport ──► harnesscpp::Harness ──► HTTP
                                ├── core::WorldTools      typed actions and visibility
                                ├── WorldToolBinding      harnesscpp toolbox over WorldTools
                                ├── core::ToolActivity    typed semantics + exact payloads
                                ├── MetricsWriter         reflected JSONL
                                └── world::World          the simulation

src/ui/                     (pigpen_ui: animation & tool formatting, links only pigpen_core;
                             pigpen_tui: FTXUI TuiApp, links FTXUI + pigpen_ui + pigpen_agent)
```

## `src/world` — the simulation

`World` is a plain value type holding the seed, blob position, score, flat item
array, observed bitset, and per-item eaten counts. It has no JSON, networking,
or callback dependencies. Actions return typed results (`MoveResult`,
`LookResult`, `EatResult`) with enum failure reasons instead of strings, and
`dump()` produces a canonical string for determinism tests. See
[World and tools](world.md).

## `src/core` — reflection-free runtime

Plain C++23 in namespace `pigpen::core` (target `pigpen_core`). It never links
harnesscpp, so including `<harnesscpp/...>` here won't compile.

| Unit | Responsibility |
|---|---|
| `config.hpp` | `Config`: endpoint, model, seed, budgets, visibility flags, and prompt templates. |
| `cli_options.cpp` | Shared `--option value` / `--option=value` CLI parser and usage text for both `pig-pen` and `pig-pen-headless`. |
| `prompt_templates.hpp` | `PromptTemplates`: every piece of text sent to the model, with built-in defaults. |
| `prompt_render.cpp` | `{name}` template syntax (`{{` / `}}` escape literals). One scanner drives both `check_template` and `render_template` so they can't drift. |
| `prompt.cpp` | `validate_prompts`, system prompt rendering from `Config`, and per-turn prompt assembly (human guidance is appended verbatim and never template-expanded). |
| `tool_responses.hpp` | Flat response structs with world outcome fields, reflected over in `src/agent`. |
| `world_tools.cpp` | Typed world actions and scenario visibility rules. No JSON, reflection, budgets, or schema code. |
| `events.hpp` | `ToolActivity` and its append-only feed, pairing typed semantics with the exact canonical argument/result JSON observed by harnesscpp. |
| `turn_transport.hpp` | `ITurnTransport` interface for sending a single turn and delivering callbacks. |
| `episode_runner.cpp` | Episode state machine (`idle → playing ⇄ paused → finished`), turn budget, cooperative cancellation, transcript, and turn/episode observers. |

## `src/agent` — harnesscpp integration

C++26 with `-freflection` in namespace `pigpen::agent` (target `pigpen_agent`).
Code belongs here only when reflection replaces hand-written schema or
serialization boilerplate. Public headers stay C++23-parseable so front ends
and tests can include them cleanly.

| Unit | Responsibility |
|---|---|
| `tool_contract.hpp` | Annotated `DirectionArguments`, `skip_null` wire response envelopes (omitting unset optionals and adding `calls_remaining_this_turn`), and static checks that all tool types are reflectable. Together with `core/tool_responses.hpp`, this is the model contract. |
| `world_tool_binding.cpp` | harnesscpp toolbox (`move`, `look`, `eat`) wrapping `core::WorldTools`, admission policy, and correlation of typed world transitions with harnesscpp dispatch observations. |
| `harness_transport.cpp` | Concrete `ITurnTransport` backed by `harnesscpp::Harness` and `harnesscpp::Conversation`. |
| `metrics_writer.cpp` | Reflected JSONL records (`header`, `tool`, `turn`, `footer`). Always emits a footer, even on early teardown. |
| `prompt_file.cpp` | Decodes JSON prompt files into `core::PromptTemplates` via schemacpp and validates them. Missing keys keep defaults; unknown keys fail with file-prefixed errors. `encode_prompts` writes canonical JSON. |
| `session.cpp` | Owns all of the above as one unit. `SessionLabels` carries `prompt_variant` and `prompt_file` into the log header. |

Two seams keep this layer easy to test:

- `ITurnTransport` lets `tests/episode_runner_tests.cpp` drive `EpisodeRunner`
  with a scripted transport, covering the entire turn loop (including mid-turn
  cancellation) without a model.
- `WorldTools` operates purely on world values and plain response structs, so
  world behavior, response shapes, and visibility flags are tested without
  reflection, JSON, or a tool registry.

For full transport integration, `harnesscpp::testing::ScriptedServer` spins up a
loopback HTTP server so `tests/harness_transport_tests.cpp` exercises real
libcurl, harnesscpp stream decoding, tool budgets, and transactional history.

### Reflection as the tool boundary

`WorldToolBinding` is a harnesscpp toolbox whose `move`, `look`, and `eat` methods
carry `schemacpp::tool` annotations. Before creating the harness, `Session`
registers a `std::shared_ptr` to the binding with a standalone
`harnesscpp::ToolRegistry` (sharing ownership). From that single declaration, harnesscpp
and schemacpp:

- derive each tool's name from the function name,
- generate closed JSON Schemas at compile time (`DirectionArguments`, or empty
  arguments for `eat`),
- strictly decode incoming arguments (mapping scoped enum identifiers directly),
- invoke the handler on the pump thread, and
- encode the response struct back to JSON.

Each handler accepts a `harnesscpp::ToolCallContext` first, records the typed world
transition plus harnesscpp's turn ID, call ID, round, and batch index, and then
matches it with the subsequent `on_tool_call` observation for the exact
canonical argument and result JSON posted to the provider. Because dispatch and
observation are serial, one pending transition slot is enough—Pig Pen never
re-encodes payloads for logging.

If harnesscpp aborts a turn before posting a tool result, no observation arrives, so
Pig Pen flushes the pending transition at turn completion (or session teardown)
with `result_dispatched: false` and `null` JSON payloads. World mutations stay
visible in the log even if harnesscpp rolls back conversation history.

harnesscpp enforces the 4-request per-turn limit before dispatch (invalid and unknown
tool calls count too), so refused and undecodable calls never become world
activity. Once the objective completes or logging fails, the admission hook
blocks any further world mutations; a log failure ends the episode once the
active turn finishes so already-executed calls can commit.

With `ToolRoundLimitPolicy::complete`, hitting `max_tool_rounds` commits the
completed rounds and preserves their history. `TurnOutcome` reports native
completion stats plus any unexecuted calls, which `EpisodeRunner` logs and
surfaces in the next turn's prompt. Pig Pen tracks executed world actions
separately since harnesscpp's counts include invalid and refused requests (and are
unavailable when a turn fails or cancels without a completion).

### `Session` as the reset unit

`Session` owns the world, conversation, `harnesscpp::Harness` and tools, runner, and
metrics writer together. There is no partial reset: restarting destroys the
`Session` and builds a fresh one.

`Session` keeps `World` at a stable address that outlives the harness, while
sharing ownership of the tool bindings with the registry. On destruction, it
flushes any pending world activity while the runner and logger are still alive,
then cancels and disconnects the transport.

Callers inspect the runner through a `const` view and control it via `Session`.
harnesscpp validates provider settings before Pig Pen opens a log file, and Pig Pen
enforces upper bounds on turn budget, tool rounds, and max output tokens.

### Front-end pumping

`Session::pump()` gives the `harnesscpp::Harness` up to 2 ms and 32 callbacks per call,
then ticks the runner. Front ends drive it from their own main loop (`pig-pen`
uses `ftxui::Loop` with ~16 ms idle sleep and ticks `WorldAnimationState` from a
monotonic clock; `pig-pen-headless` sleeps 1 ms when idle).

harnesscpp owns its background I/O worker, while all application callbacks and tools
run exclusively on the pump thread—the caller never blocks waiting for HTTP.
Cancellation is cooperative for the same reason: `stop()` requests transport
cancellation, and the episode only finishes once the terminal callback arrives
so the JSONL footer can be written before exit. If cancellation exceeds the
front end’s grace period, session teardown attempts an incomplete footer.

## `src/ui` — presentation helpers and FTXUI TUI

`WorldAnimationState` turns bursts of tool activity into a timed visual queue
so actions play back sequentially instead of teleporting, and `tool_format`
formats typed tool activities into concise transcript summaries. Because
neither depends on a toolkit or wall clocks, `tests/world_animation_tests.cpp`
and `tests/tool_format_tests.cpp` test them directly. `pigpen_ui` compiles
`WorldAnimationState` and `tool_format` and links only `pigpen_core`.

When `PIGPEN_BUILD_TUI` is `ON`, `pigpen_tui` compiles `ui::TuiApp`
and `ui::ScrollView` against FTXUI, `pigpen_ui`, and `pigpen_agent`.
The transcript merges the ordered transcript and activity feeds in linear
time. Each tab uses its own scroll position measured in terminal rows.
Because `TuiApp` exposes its root `ftxui::Component` and takes monotonic
timestamps in `tick()`, `tests/tui_app_tests.cpp` tests rendering and keyboard
interactions headlessly with `ftxui::Screen::Create(...)` and synthetic
`ftxui::Event`s.

## `src/app` — entry points

- `tui_main.cpp`: CLI parsing (`CliMode::tui`), `ftxui::Loop` pump driver, and
  `SIGINT`/`SIGTERM`/`Ctrl+C` cooperative shutdown (5 s grace timeout) for
  `pig-pen`. The process blocks termination signals before starting worker
  threads. The main loop checks pending signals even after FTXUI reinstalls
  its handlers on resume.
- `headless_main.cpp`: CLI parsing (`CliMode::headless`), `SIGINT`/`SIGTERM`
  handling (setting only a `volatile sig_atomic_t`), incremental stdout
  printing, and the exit-code policy in [Running Pig Pen](running.md#exit-codes).

## Build layout

`CMakeLists.txt` defines the Pig Pen targets, `cmake/dependencies.cmake` pins
and fetches runtime dependencies, and `cmake/testing.cmake` wires up Catch2 and
CTest. Like harnesscpp, the build splits a C++23 core from a small C++26 reflection
boundary:

| Target | Standard | Sources |
|---|---|---|
| `pigpen_world` | C++23 | `src/world` |
| `pigpen_core` | C++23 | `src/core` |
| `pigpen_agent` | C++26 + `-freflection` | `src/agent` |
| `pigpen_ui` | C++23 | `tool_format.cpp`, `world_animation.cpp` (built for TUI or tests, links only `pigpen_core`) |
| `pigpen_tui` | C++23 | `tui_app.cpp`, `scroll_view.cpp` (built when `PIGPEN_BUILD_TUI=ON`; links FTXUI, `pigpen_ui`, `pigpen_agent`) |
| `pig-pen` | C++23 | `src/app/tui_main.cpp` (built when `PIGPEN_BUILD_TUI=ON`) |
| `pig-pen-headless` | C++23 | `src/app/headless_main.cpp` (never links FTXUI) |

Because `pigpen_core` never links `harnesscpp::harnesscpp`, the C++23/reflection boundary
is enforced by the build rather than convention. `pigpen_agent` links harnesscpp and
enables C++26 privately so neither leaks to dependents; only `pigpen_agent` and
`pigpen_reflection_tests` compile with `-freflection`, and public agent headers
(`session.hpp`, `metrics_writer.hpp`, `prompt_file.hpp`) stay C++23-parseable.

Keep `pigpen_agent` limited to code where reflection replaces hand-written
schema/codec boilerplate (tool contract and toolbox, transport, reflected JSONL
records, and prompt-file decoding). Using harnesscpp's codec for logging means the
runtime needs no extra JSON library—`nlohmann/json` is a test-only dependency
used to independently verify logs and tool manifests.

The `pigpen_target()` helper applies C++23 and strict warning flags only to
Pig Pen targets; fetched dependencies are marked `SYSTEM`. See
[Building Pig Pen](building.md) for presets and options.
