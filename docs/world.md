# World and tools

The simulation is a plain C++ value type (`pigpen::world::World`) with no
knowledge of models, JSON, or networking. Typed argument and response structs
form the model boundary, and harnesscpp uses C++26 reflection to generate their JSON
Schemas and serialization code at compile time.

## The grid

- 10×10 grid surrounded by walls on all four sides (`0..9`).
- `(0,0)` is the **south-west** corner; `x` grows east and `y` grows north.
- The blob spawns at `(5,5)` on an empty cell. At the start of an episode,
  `(5,5)` is the only observed cell.

## Items

| Item | Reward | Count |
|---|---:|---:|
| berry | +1 | 6 |
| apple | +3 | 3 |
| truffle | +10 | 1 |
| toadstool | −5 | 3 |

Each seed scatters 13 items across the pen. The truffle is placed first, at
least 4 Manhattan steps from `(5,5)` so the top prize never starts right next
to the blob. The remaining items are placed on random empty cells, and the
spawn cell always stays empty.

The episode objective is complete once every positive-value item has been
eaten; leftover toadstools don't keep the episode running.

## Determinism

A world's state is completely determined by its seed and the sequence of
actions applied to it. `World::dump()` serializes the seed, blob position,
score, full item grid, observed bitset, and per-item eaten counts into a single
canonical string for byte-for-byte comparison in tests.

Pig Pen uses its own bounded random draw instead of
`std::uniform_int_distribution` (whose mapping varies across standard
libraries), so the same seed produces the exact same pen across supported
compilers.

## Tools

The model has exactly three tools. harnesscpp derives their JSON Schemas at compile
time from `tool_contract.hpp` and `tool_responses.hpp`:

- Struct member names become JSON property names.
- `world::Direction` enumerators become the allowed string values.
- Object schemas set `additionalProperties: false`, so extra arguments are
  rejected rather than ignored.

Every tool call that harnesscpp admits and decodes returns a flat reflected JSON
object with `ok`, `calls_remaining_this_turn` (remaining requests in this
turn's budget after this call), and the tool's non-null fields. Unset optional
fields are omitted rather than serialized as `null`. See
[Tool errors and limits](#tool-errors-and-limits) for budget and round rules.

### `look(direction)`

Scans every cell from the blob to the wall in `direction`, marks those cells as
observed, and returns only occupied cells along with their exact coordinates.

Arguments:

```json
{"direction": "north"}
```

Response:

```json
{
  "calls_remaining_this_turn": 3,
  "direction": "north",
  "items": [{"distance": 2, "item": "berry", "position": {"x": 5, "y": 7}}],
  "ok": true,
  "wall_at_distance": 5
}
```

`items` leaves out empty cells and never includes the blob's own cell.
`distance` starts at `1`, and `wall_at_distance` is one past the last visible
cell—so an empty `items` array means cells `1` through `wall_at_distance - 1`
are all empty.

### `move(direction)`

Steps one cell in `direction` and marks the new cell as observed. **Moving onto
an item never eats it** and never changes the score (easily the rule models
trip over most).

Response:

```json
{
  "calls_remaining_this_turn": 2,
  "item_here": "apple",
  "ok": true,
  "position": {"x": 5, "y": 6}
}
```

Bumping into a wall is a normal, recoverable outcome rather than a protocol
error:

```json
{
  "calls_remaining_this_turn": 1,
  "ok": false,
  "position": {"x": 5, "y": 9},
  "reason": "wall"
}
```

### `eat()`

Takes **no arguments** (pass `{}`). Consumes the item on the blob's current
cell and adds its reward to the score.

Response when an item is present:

```json
{
  "ate": "truffle",
  "calls_remaining_this_turn": 0,
  "ok": true,
  "reward": 10,
  "score": 11
}
```

Response on an empty cell:

```json
{
  "calls_remaining_this_turn": 2,
  "ok": false,
  "reason": "nothing_here"
}
```

### Tool errors and limits

harnesscpp handles JSON parsing, schema validation, argument decoding, and the turn
call budget. Each conversation turn allows at most **4** tool requests across
all rounds and batches. Calls to unknown tools and calls with invalid arguments
count against that budget too.

Invalid and over-budget requests never reach `WorldTools` and never create
world activity. Instead, harnesscpp replies with an error telling the model what went
wrong (or asking it to wrap up without calling more tools):

```json
{"error":"$.direction is not a declared enumerator; must be one of: north, south, east, west"}
```

```json
{"error":"tool call limit for this turn reached; respond without calling tools"}
```

Once a turn has used its 4 requests, harnesscpp also sends `tool_choice: "none"` on
that turn's follow-up requests. The tools stay declared, so the earlier tool
history stays valid, but the server won't let the model call them. The error
above is a backstop. You'll see it when calls past the limit come in the same
batch, or when a server ignores `tool_choice`.

harnesscpp's admission hook also rejects further world actions (including later calls
in the same batch) once either:

- the objective is complete, or
- Pig Pen fails to write the episode log.

The active turn still finishes and keeps the results of calls that already ran.
Ordinary world outcomes like hitting a wall or eating an empty cell are typed
responses, not protocol errors.

Pig Pen runs with `ToolRoundLimitPolicy::complete`: when a turn hits
`max_tool_rounds`, harnesscpp commits the rounds that ran and preserves their
history, dropping any extra requested calls. The log's `turn` record notes how
many calls were dropped, and the next turn's prompt lets the model know.

## What the model sees

Three `Config` flags restrict what Pig Pen reveals to the model without
altering the underlying simulation, true score, or log:

| Config field | CLI flag | Effect |
|---|---|---|
| `known_item_values` | `--hidden-values` (sets `false`) | `true`: system prompt includes the full reward table. `false`: tells the model values are hidden and must be learned from tool feedback. |
| `reward_feedback` | `--no-reward-feedback` (sets `false`) | `true`: successful `eat()` includes `reward` and `score`. `false`: both fields are omitted. |
| `opaque_look` | `--opaque-look` (sets `true`) | `true`: `look()` reports occupied cells as `"something"` without naming the item. |

`src/core/prompt.cpp` renders the system prompt and per-turn messages from
`PromptTemplates` (`src/core/prompt_templates.hpp`), which can be overridden
via a [prompt file](prompts.md). The system prompt covers the coordinate
system, the three tools, whichever visibility flags are active, and the turn /
tool budgets.

On every turn, Pig Pen sends a short automatic turn prompt and appends at most
one queued human guidance message (in FIFO order) under its own heading. If a
turn finishes without a single decoded world-tool call, the next turn's
automatic prompt reminds the model to call a tool before narrating.
