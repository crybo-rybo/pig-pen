# pig-pen

Drop a local LLM into a 10×10 pen as a tiny blob and watch it try to feed itself.

The blob can't see the screen. All it gets are three tools: `look`, `move`, and
`eat` (wired up with [Scry](https://github.com/crybo-rybo/scry)). Your job is to
sit back, watch it stumble around the pen, and see whether it hunts down the
truffle or happily snacks on a poisonous toadstool.

![The Pig Pen GUI during an episode, with the blob looking north.](docs/images/pig-pen-gui.png)

## How the game works

- **The pen**: a walled 10×10 grid (`0` to `9`, with `(0,0)` in the south-west
  corner). The blob spawns at `(5,5)`.
- **The snacks**: each seed scatters 13 items around the pen:
  - 6 berries (**+1**)
  - 3 apples (**+3**)
  - 1 truffle (**+10**)
  - 3 toadstools (**−5**)
- **The tools**:
  - `look(direction)` scans all the way to the wall and reports any items it spots.
  - `move(direction)` steps one cell. Walking onto food does **not** eat it (models
    forget this all the time).
  - `eat()` eats whatever is under the blob.
- **Deterministic worlds**: same seed + same moves = exact same pen every time.
  Every run also saves a JSONL log under `logs/` so you can inspect it later.

You can run Pig Pen in two ways:

- **`pig-pen`**: desktop GUI where you watch the blob explore in real time, read
  its narration, inspect tool calls, tweak settings, and nudge it with optional
  guidance messages.
- **`pig-pen-headless`**: CLI runner for quick terminal runs and scripts.

## Let an LLM play

### 1. Grab the prerequisites

You'll need:

- GCC 16.2+ (for C++26 reflection)
- CMake 3.31+ and Ninja
- `libcurl`
- OpenGL 3.2+ (for the GUI)
- Python 3 (for the test suite)
- [`just`](https://github.com/casey/just) (optional, for the short commands below)

CMake fetches everything else automatically. Need distro packages or macOS
instructions? See [Building Pig Pen](docs/building.md).

### 2. Start a local model server

By default, Pig Pen talks to Ollama at `http://127.0.0.1:11434/v1` (any
OpenAI-compatible server works via `--base-url`). Pull whatever tool-calling
model you want to test:

```sh
ollama pull YOUR_MODEL
```

### 3. Build and run

Start the GUI and drop your model straight into the pen:

```sh
just run dev --model YOUR_MODEL
```

Or run a quick 4-turn episode in your terminal:

```sh
just run-headless dev --model YOUR_MODEL --turns 4 --seed 42
```

No `just`? Plain CMake works too:

```sh
cmake --preset dev
cmake --build --preset dev
./build/dev/pig-pen --model YOUR_MODEL
./build/dev/pig-pen-headless --model YOUR_MODEL --turns 4 --seed 42
```

If you launch `pig-pen` without `--model`, the window opens idle and waits for
you to type a model name in **Controls** and hit **Play**.

## Make it harder

Want to see how a model handles less information? Flip on any combination of
these flags (or pick a preset like **Blind learning** in the GUI's **Controls**
panel):

| Flag | What it hides |
|---|---|
| `--hidden-values` | Leaves the item point table out of the system prompt. |
| `--no-reward-feedback` | Hides the `reward` and `score` fields from `eat()` results. |
| `--opaque-look` | Makes `look()` report occupied cells as `"something"` instead of naming the item. |

The simulation, true score, and log always track reality even when the model is
flying blind. See [What the model sees](docs/world.md#what-the-model-sees) for
details.

## Running the tests

```sh
just test   # build and run the test suite
just ci     # run all GitHub PR checks locally
just fmt    # format C++ and Python files
```

The test suite runs offline with no model server required. See
[Testing](docs/testing.md) for more.

## More docs

- [Building](docs/building.md) — prerequisites, presets, CMake options, and macOS setup
- [Running](docs/running.md) — CLI flags, exit codes, and GUI panels
- [World & tools](docs/world.md) — grid rules, tool schemas, and JSON responses
- [Prompt files](docs/prompts.md) — customize the prompts with JSON templates
- [Logs](docs/logs.md) — JSONL log format and handy `jq` snippets
- [Testing](docs/testing.md) — what's in the suite and how to run slices of it
- [Architecture](docs/architecture.md) — layers, reflection boundary, and ownership
