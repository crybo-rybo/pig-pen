# Running Pig Pen

Both the GUI and CLI connect to an OpenAI-compatible chat endpoint. By default,
they talk to Ollama at `http://127.0.0.1:11434/v1`. Pig Pen doesn't pick a
default model, so pull one first:

```sh
ollama serve          # if Ollama isn't already running
ollama pull YOUR_MODEL
```

To use another OpenAI-compatible server, pass `--base-url` (CLI) or edit
**Base URL** (GUI). If `PIGPEN_API_KEY` is set in your environment, Pig Pen
sends it as the bearer token. Local Ollama doesn't need a key.

The model plays autonomously—you don't have to chat with it to keep it moving.
The system prompt explains the pen and tools, and Pig Pen sends a short
automatic turn prompt on every turn until the episode ends.

## Headless CLI

```sh
./build/dev/pig-pen-headless --model YOUR_MODEL --turns 4 --seed 42
```

`--model` is required and passed straight through to the server unchanged:

```sh
./build/dev/pig-pen-headless --model llama3.1:8b-instruct-q4_K_M
```

The CLI prints:

- Session settings and the log file path at startup (`prompts=` shows the
  `--prompts` path, or `built-in`).
- Streamed assistant text chunks as they arrive.
- One line per decoded world-tool call, including the blob's position before
  and after.
- A final summary line when the episode finishes.

```
session model="llama3.1:8b-instruct-q4_K_M" base_url="http://127.0.0.1:11434/v1" seed=42 turns=4 max_tool_rounds=5 max_world_tool_calls_per_turn=4 max_output_tokens=2048 temperature=0 top_p=unset reasoning_mode=disabled sampling_seed=unset prompts=built-in
log_path="logs/20260807-101500-123-llama3.1_8b-instruct-q4_K_M-42.jsonl"
tool[turn=1,tick=1] look args={"direction":"north"} result={"calls_remaining_this_turn":3,"direction":"north","items":[...],"ok":true,"wall_at_distance":5} position=(5,5)->(5,5)
assistant[turn=1]: I
assistant[turn=1]:  scanned
assistant[turn=1]:  north
summary finish_reason=turn_budget turns_used=4 turn_budget=4 score=1 tool_calls=7
log_path="logs/20260807-101500-123-llama3.1_8b-instruct-q4_K_M-42.jsonl"
```

Assistant output is printed one chunk per line as it streams. For the assembled
text of each turn, check the JSONL log. Tool lines go to stdout; errors,
timeouts, and signal notices go to stderr.

Each provider request is capped at `--max-output-tokens` (default `2048`). The
built-in prompt nudges the model to call tools instead of rambling or writing
out long plans. For per-turn call budgets and round limits, see
[Tool errors and limits](world.md#tool-errors-and-limits).

### Options

| Flag | Default | Description |
|---|---|---|
| `--base-url URL` | `http://127.0.0.1:11434/v1` | Model server endpoint. |
| `--model NAME` | *(required)* | Exact model identifier sent to the server. |
| `--seed INTEGER` | `0` | World seed (controls item placement). |
| `--turns INTEGER` | `20` | Turn budget (`1`–`10000`). |
| `--max-tool-rounds INTEGER` | `5` | Maximum tool rounds per turn (`1`–`64`). |
| `--max-output-tokens INTEGER` | `2048` | Output token cap per request (`1`–`131072`). |
| `--temperature NUMBER` | `0.0` | Sampling temperature (`0.0`–`2.0`), independent of world seed. |
| `--top-p NUMBER` | *(unset)* | Nucleus sampling `top_p` (`0.0`–`1.0`); omitted when unset. |
| `--reasoning-mode MODE` | `disabled` | `disabled` (sends `reasoning_effort: "none"`) or `provider_default` (omits it). |
| `--sampling-seed INTEGER` | *(unset)* | Provider sampling seed (`0`–`4294967295`); sent as `seed` only when set. |
| `--timeout-seconds INTEGER` | `300` | Wall-clock timeout for the episode (`1`–`86400`). |
| `--log-dir PATH` | `logs` | Directory for the JSONL log file. |
| `--prompts FILE` | *(built-in)* | Custom JSON prompt templates (see [Prompt files](prompts.md)). |
| `--prompt-variant NAME` | `default` | Free-form label recorded in the log header (does not alter prompts). |
| `--input TEXT` | *(none)* | Human guidance appended to the first turn's instruction. |
| `--hidden-values` | off | Omit the item reward table from the system prompt. |
| `--no-reward-feedback` | off | Omit `reward` and `score` from `eat()` responses. |
| `--opaque-look` | off | Report occupied cells in `look()` as `"something"` instead of naming the item. |
| `--help` | | Print usage and exit. |

Value flags accept both `--seed 42` and `--seed=42`. The last four flags take
no value.

`--seed` and `--sampling-seed` are completely separate: `--seed` determines the
pen layout, while `--sampling-seed` asks the model server for best-effort
repeatable sampling. On the same server, keeping the model, prompt,
temperature, and sampling seed fixed often replays the same run, but providers
don't guarantee strict determinism—especially across different servers or
versions.

The three scenario flags only change what the model is told; the simulation,
score, and log always record ground truth. See
[What the model sees](world.md#what-the-model-sees).

### Exit codes

| Code | Meaning |
|---|---|
| `0` | Episode finished with at least one decoded world-tool call. |
| `1` | Runtime error, or episode ended with `error`, `cancelled`, or `stopped`. |
| `2` | Invalid CLI arguments, or `--prompts` failed to load. |
| `3` | Episode hit `--timeout-seconds`. |
| `4` | Failed to write the metrics log. |
| `5` | Episode finished with zero decoded world-tool calls. |
| `130` / `143` | Interrupted by `SIGINT` / `SIGTERM`. |

`SIGINT` and `SIGTERM` trigger cooperative cancellation: the CLI keeps pumping
until the in-flight turn's cancel callback arrives so the JSONL footer is still
written cleanly before exiting. On a timeout, the CLI waits up to 15 seconds
for cancellation before giving up. If the metrics writer fails, the episode
ends immediately with finish reason `error` and exit code `4`.

## GUI

```sh
./build/dev/pig-pen --model YOUR_MODEL
```

Passing `--model NAME` fills in **Model** and starts the episode right away.
`--base-url URL` and `--prompts FILE` pre-fill their fields in **Settings** in
the same way. All three accept `--option=value`.

Without `--model`, the GUI opens idle until you enter a model name in the top
bar (or **Settings**) and press **Play** or **Reset**. Panels are dockable and
save their layout to `imgui.ini` in the working directory.

- **Top bar**: Always-visible **Model** input, **Play / Pause / Stop / Reset**,
  **Seed** + **Reroll**, live **Score**, **Turn** counter, and episode state
  badge (`IDLE`, `PLAYING` / `THINKING`, `PAUSED`, `CLEARED`, `FINISHED`, or
  `ERROR`).
- **World**: The 10×10 pen with `0`–`9` axis labels and `(0,0)` at the
  south-west corner. Unseen cells have a dark fog-of-war tint; observed cells
  have a teal highlight. An item legend sits right below the grid alongside the
  blob's position, what it is standing on, and the last action. Bursts of tool
  calls animate one step at a time instead of teleporting. Hover any cell to
  inspect its coordinates, item, and observed status.
- **Transcript**: Turn-by-turn readable tool pills (e.g.
  `look north -> berry (6,9)`) and streamed model narration, with full raw JSON
  payloads available on hover. Scrolls automatically by default, optionally
  shows automatic turn prompts, and flags turns with zero decoded world-tool
  calls.
- **Event Log**: Searchable monospace table of every decoded world-tool call
  (tick, turn, tool, raw arguments, raw result).
- **Settings**:
  - *Connection*: Base URL and model name.
  - *Scenario*: Preset dropdown (**Default**, **Hidden values**, **No reward
    feedback**, **Opaque look**, **Blind learning**) plus individual checkboxes
    (toggling a checkbox switches the dropdown to **Custom**). The preset name
    is saved to the log as `prompt_variant`. **Prompt file** loads a JSON
    template file (empty = built-in) and reloads it on every **Reset**, showing
    inline errors without discarding the current session if loading fails.
  - *Session & Sampling*: World seed (with **Reroll + Reset**), turn budget,
    tool rounds per turn, max output tokens, temperature, optional `top_p`,
    **Disable reasoning** toggle, and optional sampling seed. Use the
    checkboxes next to `top_p` and sampling seed to include them in requests.
    All session settings apply on **Reset**.
  - *Playback*: Animation speed slider (applies immediately).
  - *Active Session & System prompt*: Metrics log path and a collapsible view
    of the rendered system prompt for the active session.
- **Stats**: Live score, turn progress bar, last turn latency, finish reason,
  per-item eat counts, per-tool call counts, eat success/failure totals, and a
  **Diagnostics** section for callback/transport/animation queue depths.

Editing connection or scenario settings never mutates a running episode—a
banner appears (`"Settings changed — press Reset to apply."`) until you hit
**Reset**, which tears down the session and spins up a fresh world,
conversation, tool registry, and log.

## How an episode ends

Every finished episode records one of five `finish_reason` values in its log
footer:

| Reason | When it happens |
|---|---|
| `turn_budget` | The model used all turns in the budget. |
| `objective_complete` | Every positive-value item has been eaten (remaining toadstools don't matter). |
| `stopped` | You clicked **Stop**, or the CLI caught a signal or timed out. |
| `cancelled` | The active model turn ended via cancellation. |
| `error` | A terminal failure in the transport, model turn, or metrics writer (Pig Pen does not retry). |

Closing the window or hitting **Reset** mid-episode still writes a footer with
`"complete": false` and `"finish_reason": "abandoned"`, so logs are never left
truncated.
