# Testing Pig Pen

```sh
just test   # build the dev preset and run ctest
just ci     # format + lint + dev/release/headless builds and tests
```

Without `just`:

```sh
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

The test suite finishes in a few seconds. Once CMake has fetched dependencies,
**no model server or internet access is needed**. Unit tests use fake
transports and Scry's scripted loopback HTTP server, and the CLI integration
tests send real Scry/libcurl traffic to a local Python stub. Tests need to bind
to `127.0.0.1`. Unix TUI integration tests also open a pseudoterminal.

Configure also checks reflection support up front: it requires GCC 16.2+ and
Python 3, and asks Scry to probe for the P2996/P3394 reflection features Pig
Pen relies on so unsupported toolchains fail fast before compilation.

## What's in the suite

CTest runs two groups of tests.

### Catch2 binaries

- `pigpen_tests` (C++23)
- `pigpen_reflection_tests` (C++26 + `-freflection`, containing only
  `scry_transport_tests.cpp` so Scry headers stay isolated)

`catch_discover_tests` registers each test case individually:

| File | Covers |
|---|---|
| `tests/cli_options_tests.cpp` | Shared CLI option parsing for both `headless` and `tui` modes, `--opt val` / `--opt=val`, flag rejection, range bounds, and usage text. |
| `tests/world_tests.cpp` | Grid constants, seeded item placement, movement and wall collisions, `look` rays, `eat` and scoring, objective completion, and byte-for-byte seed determinism via `World::dump()`. |
| `tests/world_tools_tests.cpp` | Flat typed tool responses plus the `opaque_look` and `reward_feedback` toggles. |
| `tests/scry_transport_tests.cpp` | Full HTTP/libcurl round trips against `scry::testing::ScriptedServer`: compile-time reflected schemas, `skip_null` wire encoding, `calls_remaining_this_turn`, standalone registry manifests, turn call budgets across batches/turns, wire-level `tool_choice: "none"` once the budget is spent, model-visible decode errors, `top_p` and `reasoning_mode` forwarding, recoverable `FinishReason::length` truncation, exact dispatch payloads, dispatch-failure and shutdown side effects, post-completion/log-failure admission refusals, round-limit history preservation, cancellation, transport lifetime, attempt counts, formatted provider error details, and stream diagnostics (such as malformed tool arguments on an HTTP 200) reaching the turn error. |
| `tests/prompt_tests.cpp` | Config defaults, prompt-flag effects (including hidden values), and separation of automatic recovery notices from human guidance. |
| `tests/episode_runner_tests.cpp` | Turn loop via scripted transport: turn budget exhaustion, pause/resume, stop cancelling an active turn, objective completion, terminal/log errors, and queued guidance. |
| `tests/prompt_file_tests.cpp` | `prompts/default.json` matching compiled defaults, `prompts/terse.json` partial overrides, encode/decode round trips, and file/field diagnostics on unknown keys, non-string values, bad JSON, invalid placeholders, and missing files. |
| `tests/metrics_writer_tests.cpp` | Header/tool/turn/footer reconciliation, header prompt fields, abandoned footer on early destruction, and footer finality. |
| `tests/session_tests.cpp` | Config validation and atomic ownership of the seeded world and registered tool harness. |
| `tests/tool_format_tests.cpp` | Human-readable formatting of decoded `look`, `move`, and `eat` tool activities for interactive transcripts. |
| `tests/world_animation_tests.cpp` | Turning the typed activity feed into an ordered visual timeline using caller-supplied timestamps. |
| `tests/tui_app_tests.cpp` | Offscreen FTXUI rendering and synthetic-event tests for `pigpen::ui::TuiApp` (compiled when `PIGPEN_BUILD_TUI=ON`): 10×10 grid axes/items/fog-of-war/look & eat highlights, tab switching, guidance focus safety, speed controls, and staying open after episode finish until `q`. |

### CLI tests

Registered in `cmake/testing.cmake`:

- `pigpen_tui_integration` (`tests/tui_integration_tests.py`, Unix with the TUI
  enabled) drives the fullscreen binary in a pseudoterminal. It checks input
  isolation, multi-turn guidance and tools, scrolling through a long response,
  wrapped JSON, redirected streams, provider errors, keyboard cancellation,
  external signals and suspension/resume. On Linux it limits the log file size
  to exercise a metrics write failure.
- `pigpen_headless_integration` (`tests/headless_integration_tests.py`): runs
  `pig-pen-headless` against a loopback OpenAI-compatible stub over real
  Scry/libcurl, checking CLI flag forwarding (`--sampling-seed`,
  `--max-output-tokens`, `--top-p`, `--reasoning-mode`), tool results returned
  to the provider, stdout, JSONL logs, exit code `0` (valid `move`), exit code
  `5` (schema-invalid calls only), `--prompts` overrides, and exit code `2` on
  bad placeholders.
- `pigpen_headless_help` / `pigpen_tui_help` / `pigpen_tui_requires_model`:
  verify `--help` exits `0` and missing `--model` is rejected (TUI checks are
  registered when `PIGPEN_BUILD_TUI=ON`).
- `pigpen_headless_requires_model`, `pigpen_headless_rejects_invalid_bounds`
  (`--max-tool-rounds 65`), `pigpen_headless_rejects_invalid_temperature`
  (`--temperature nan`), and `pigpen_headless_rejects_invalid_sampling_seed`
  (above 32-bit range): verify option error diagnostics.
- `pigpen_headless_graceful_sigint` / `_sigterm`
  (`tests/headless_signal_tests.py`, UNIX only): starts a loopback stub, passes
  a tagged model identifier, verifies it reaches the HTTP request and log
  header, and checks that `SIGINT`/`SIGTERM` produce exit status `128 + signal`,
  `attempts: null` on the cancelled turn, and a clean JSONL footer.

## Running a subset of tests

```sh
ctest --preset dev -R world              # filter by CTest name
./build/dev/pigpen_tests --list-tests
./build/dev/pigpen_tests "[determinism]" # filter by Catch2 tag
./build/dev/pigpen_tests -s "eating consumes each item and applies its reward"
./build/dev/pigpen_reflection_tests --list-tests
```

## Smoke-testing with a real model

The automated suite intentionally never talks to a real model. To test the full
stack against a live server, run a short headless episode and check its exit
code:

```sh
./build/dev/pig-pen-headless --model YOUR_MODEL --turns 2 --seed 42 --timeout-seconds 120
echo $?
```

Exit code `0` means the episode finished with at least one decoded world-tool
call; exit code `5` means the model never made a valid world-tool call (see
[Exit codes](running.md#exit-codes) and [Logs](logs.md)).

> **Tip:** `pig-pen-headless` writes to `logs/` in your current working
> directory. `cd` into a temporary directory (or pass `--log-dir`) if you don't
> want scratch runs mixed into the project's `logs/`.

`SCRY_BUILD_TESTING_SUPPORT` tracks `PIGPEN_BUILD_TESTS`, so Scry's scripted
server only links into `pigpen_reflection_tests` and never ships in production
binaries. The Python loopback tests remain alongside it to cover CLI startup
and OS signals end to end.
