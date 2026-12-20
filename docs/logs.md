# Logs

Every session writes a JSONL log file:

```
logs/<timestamp>-<model>-<seed>.jsonl
```

For example: `logs/20260807-064512-538-acme_pig-model_Q4_K_M-42.jsonl`.
Timestamps are local time with milliseconds, and filename-unfriendly characters
in the model name are replaced with `_`. If a filename already exists, Pig Pen
appends `-1`, `-2`, etc.—it never overwrites an existing log. Pass `--log-dir`
to write logs elsewhere.

Each file starts with one `header` line, ends with one `footer` line, and logs
`tool` and `turn` records in between in the order they happen. Keys are written
in sorted order on disk (the examples below group keys for readability).

The keys `scry_turn_id` and `scry_tools` retain their original names so log
readers can process runs from before and after the move to harnesscpp.

## `header`

Written when the session is created, before connecting to the model.

```json
{"type":"header","model":"acme/pig-model:Q4_K_M","base_url":"http://127.0.0.1:11434/v1",
 "temperature":0.2,"top_p":null,"max_output_tokens":2048,"reasoning_mode":"disabled","seed":42,"sampling_seed":null,"started_at":"2026-08-07T06:45:12-0400","prompt_variant":"default",
 "prompt_file":null,"prompts":{"description":"","system":"{embodiment}\n...", ...},
 "system_prompt":"You are an autonomous blob embodied in a walled 10 by 10 pen. ...",
 "scenario":{"grid":{"width":10,"height":10},"spawn":{"x":5,"y":5},
   "items":{"berry":6,"apple":3,"truffle":1,"toadstool":3},
   "turn_budget":2,"max_tool_rounds":5,"max_world_tool_calls_per_turn":4,
   "known_item_values":true,"reward_feedback":true,"opaque_look":false}}
```

| Field | Description |
|---|---|
| `prompt_variant` | Value of `--prompt-variant` (default `"default"`). |
| `prompt_file` | Path passed to `--prompts`, or `null` when using built-in templates. |
| `prompts` | Full set of prompt templates used for the run (a valid prompt file; see [Replaying prompts from a log](prompts.md#replaying-prompts-from-a-log)). |
| `system_prompt` | Rendered system prompt sent to the model. |
| `temperature` | Model sampling temperature (separate from the deterministic world `seed`). |
| `top_p` | Optional nucleus sampling `top_p` (`null` when unset). |
| `reasoning_mode` | `disabled` (`reasoning_effort: "none"`) or `provider_default` (omitted). |
| `sampling_seed` | Optional provider sampling seed (`null` when unset). |
| `max_output_tokens` | Per-request output token limit requested from the provider. |
| `max_world_tool_calls_per_turn` | Per-turn call budget enforced by harnesscpp (invalid calls count too). |

The header captures everything needed to describe the run, though model
sampling itself may still vary on replay even with a sampling seed.

## `tool`

Written once per decoded world-tool call. Calls rejected by harnesscpp during
admission, budget checks, protocol parsing, or schema validation never reach
the world layer and don't produce a `tool` record.

```json
{"type":"tool","turn":1,"tick":2,"tool":"look",
 "scry_turn_id":1,"call_id":"call_2","round":1,"index":1,
 "args":{"direction":"south"},
 "result":{"calls_remaining_this_turn":2,"direction":"south","items":[{"distance":1,"item":"berry","position":{"x":5,"y":4}}],"ok":true,"wall_at_distance":6},
 "before":{"x":5,"y":5},"after":{"x":5,"y":5},"action_executed":true,"result_dispatched":true,"score_after":0}
```

| Field | Description |
|---|---|
| `tick` | Monotonically increasing counter across the episode. |
| `turn` | Pig Pen episode turn number. |
| `before`, `after` | Blob coordinates before and after the call (identical for `look`, `eat`, and wall-blocked `move`). |
| `action_executed` | Always `true` for world records (refused calls never enter the activity feed). |
| `scry_turn_id`, `call_id`, `round`, `index` | Metadata from harnesscpp's tool call context (`round` is 1-based; `index` is 0-based within a batch). |
| `args`, `result` | Exact canonical JSON payloads observed by harnesscpp as sent to/from the provider (e.g., `"something"` under `--opaque-look`). |
| `result_dispatched` | `false` if a world action ran but the turn failed before harnesscpp could post its result; `args` and `result` are `null`, while `before`, `after`, and `score_after` still reflect reality. |

## `turn`

Written and flushed once per conversation turn when it finishes.

```json
{"type":"turn","turn":1,"status":"completed",
 "user_message":"Automatic turn instructions:\nContinue exploring autonomously. ... Turn 1 of 2.",
 "assistant_text":"I have explored the pen and found valuable items. ...",
 "error":"","input_tokens":1699,"output_tokens":198,"attempts":2,"tool_calls":2,
 "zero_tool_turn":false,"output_truncated":false,"latency_ms":2499,
 "scry_tools":{"rounds":1,"calls":2,"rejected_calls":0,
   "round_limit_reached":false,"unexecuted_calls":0}}
```

| Field | Description |
|---|---|
| `status` | `completed`, `cancelled`, or `error`. |
| `error` | Empty on completed turns. On provider failures: harnesscpp's message plus HTTP status, sanitized provider error code, and provider request ID when available (e.g. `provider rejected the request (HTTP 404, openai:model_not_found)`). |
| `tool_calls` | Number of decoded world-tool calls executed in this turn. |
| `zero_tool_turn` | `true` when the turn only produced narration or invalid tool calls. |
| `output_truncated` | `true` when the final assistant text hit `max_output_tokens` (`finish_reason: "length"`). harnesscpp commits the turn and the episode continues. |
| `input_tokens`, `output_tokens` | Provider-reported token counts. |
| `attempts` | Provider request attempts (including retries). On failure, the attempt number that failed; `0` if none were attempted; `null` when harnesscpp doesn't report it (including cancelled turns). |
| `latency_ms` | Locally measured turn duration. |
| `scry_tools` | Tool stats from harnesscpp's completion (see below), or `null` if the turn failed/cancelled without a completion. |

Fields inside `scry_tools`:

| Field | Description |
|---|---|
| `calls` | Total tool requests, including unknown, undecodable, and refused calls. |
| `rejected_calls` | Admission and budget refusals (excludes decode errors). |
| `rounds` | Number of dispatched tool rounds. |
| `round_limit_reached`, `unexecuted_calls` | Calls dropped when the round limit completed the turn (not counted in `calls` or the activity feed). |

When `scry_tools` is `null` (turn failed or cancelled without a completion),
`tool_calls` still counts any world actions that already executed.

## `footer`

```json
{"type":"footer","complete":true,"finish_reason":"turn_budget","error":"",
 "final_score":0,"items_eaten":{"apple":0,"berry":0,"toadstool":0,"truffle":0},
 "tool_call_counts":{"eat":6,"look":3,"move":0},
 "turns_used":2,"duration_ms":3186}
```

`complete: true` means the episode reached a normal terminal state
(`turn_budget`, `objective_complete`, `stopped`, `cancelled`, or `error`).

If the session is cut short mid-episode (early teardown or process exit), the
writer still emits a footer with `"complete": false` and
`"finish_reason": "abandoned"`. Footers are final—nothing is written after one,
and a footer is never written twice.

## Reading logs with `jq`

Inspect the header, footer, and all decoded world-tool calls together:

```sh
jq -s '{header: first, footer: last, tools: [.[] | select(.type == "tool")]}' \
  logs/<run>.jsonl
```

Print a compact trace of every world-tool call:

```sh
jq -r 'select(.type=="tool")
  | "\(.tick) \(.tool) \(.args) -> \(.result | tostring[0:80])"' logs/<run>.jsonl
```

Find turns with harnesscpp budget or admission refusals:

```sh
jq -c 'select(.type=="turn" and (.scry_tools.rejected_calls // 0) > 0)' logs/<run>.jsonl
```

Compare outcomes across multiple runs:

```sh
for f in logs/*.jsonl; do
  jq -c --arg f "$f" 'select(.type=="footer")
    | {run:$f, score:.final_score, reason:.finish_reason, tools:.tool_call_counts}' "$f"
done
```

Because the seed completely determines the world layout, two runs with the same
seed and turn budget differ only in what the model chose to do—you can diff
their `tool` records directly.
