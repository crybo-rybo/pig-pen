# Prompt files

Every piece of text Pig Pen sends to the model—the system prompt, automatic
turn instructions, and recovery notices—comes from templates defined in
`core::PromptTemplates` (`src/core/prompt_templates.hpp`). A prompt file is a
JSON file that overrides any subset of those templates. Tool schemas are
derived from the reflected C++ tool contract by Scry, so prompt files don't
change them.

Pass a prompt file to the CLI with `--prompts`:

```sh
./build/dev/pig-pen-headless --model YOUR_MODEL --prompts prompts/terse.json
```

In the GUI, enter the path in **Controls → Prompt file** (or pass
`--prompts FILE` on startup). Expand **System prompt** in **Controls** to
inspect the rendered prompt for the current session (see
[GUI](running.md#gui)).

## Format

A prompt file is a single JSON object mapping template names to strings. Any
omitted key falls back to its built-in default, so you only need to include the
templates you want to change. For example, `prompts/terse.json` only overrides
`description` and `turn_instructions`:

```json
{
  "description": "Shorter turn instructions; every other template keeps its built-in text.",
  "turn_instructions": "Turn {turn} of {turn_budget}. Make up to {max_tool_calls} world-tool calls, then summarize in one sentence."
}
```

`prompts/default.json` holds every built-in template (a unit test keeps it in
sync with the compiled defaults). Copy it as a starting point for new variants.

Pig Pen refuses to start an episode if a prompt file has:

- an unknown key (so typos fail loudly instead of being ignored),
- a non-string value,
- invalid JSON or an unreadable file path, or
- an invalid placeholder or unescaped brace.

Error messages prefix every line with the file path and field name:

```
option error: my.json: $ contains unknown member "turn_instruction"
option error: my.json: prompts.limits: unknown placeholder {turn}; allowed: spawn_x, spawn_y, turn_budget, max_tool_rounds, max_tool_calls
```

Prompt-file errors exit the CLI with code `2`. `Session::create` runs the same
validation on programmatically constructed templates too.

## Templates and placeholders

`{name}` substitutes a value; `{{` and `}}` render as literal `{` and `}`. Any
other bare brace or empty `{}` is rejected.

| Template | Purpose |
|---|---|
| `description` | Author notes; never sent to the model. |
| `system` | Combines the sections below into the final system prompt. |
| `embodiment`, `coordinates`, `world_tools`, `limits` | Core system prompt sections. |
| `known_values` / `hidden_values` | Item values section (`--hidden-values` selects `hidden_values`). |
| `transparent_look` / `opaque_look` | Look behavior section (`--opaque-look` selects `opaque_look`). |
| `reward_feedback` / `withheld_feedback` | Eat feedback section (`--no-reward-feedback` selects `withheld_feedback`). |
| `turn_instructions` | Automatic prompt sent on every turn. |
| `zero_tool_correction` | Appended after a turn with zero decoded world-tool calls. |
| `round_limit_notice` | Appended after a turn where the round limit dropped calls. |
| `guidance_header` | Heading inserted before human guidance. |

Available in every template except `description` and `guidance_header`:

| Placeholder | Value |
|---|---|
| `spawn_x`, `spawn_y` | Blob starting coordinates. |
| `turn_budget` | Episode turn budget (`--turns`). |
| `max_tool_rounds` | Tool rounds per turn (`--max-tool-rounds`). |
| `max_tool_calls` | World-tool call limit per turn (`4`). |

Additional template-specific placeholders:

| Template | Extra placeholders |
|---|---|
| `system` | `embodiment`, `coordinates`, `world_tools`, `item_values`, `look`, `feedback`, `limits` (already rendered) |
| `turn_instructions`, `zero_tool_correction` | `turn`, `turns_remaining` (`turn_budget - turn`) |
| `round_limit_notice` | `turn`, `turns_remaining`, `unexecuted_tool_calls` |
| `description`, `guidance_header` | None (any placeholder is an error). |

## Assembly

Each system prompt section is rendered with its placeholders first, and then
inserted into `system` in one pass—section output isn't re-scanned, so `{{`
inside a section becomes a literal `{`. The default `system` template is:

```
{embodiment}\n{coordinates}\n{world_tools}\n{item_values}\n{look}\n{feedback}\n{limits}\n
```

A custom `system` template can reorder or omit sections freely.

Each turn message is assembled in a fixed order:

1. `turn_instructions`
2. `zero_tool_correction` (if the previous turn had zero decoded world-tool calls)
3. `round_limit_notice` (if the previous turn's round limit dropped calls)
4. `guidance_header` + the human guidance text (if guidance was queued)

Human guidance is never template-expanded: typing `{turn}` delivers `{turn}`
verbatim.

## Iterating on a prompt

Pig Pen reloads the prompt file every time it creates a session:

1. Copy `prompts/default.json` to a new file and edit it.
2. Run with `--prompts your-file.json`.
3. Inspect `system_prompt` in the log header and `user_message` in each `turn`
   record, then tweak and re-run.

In the GUI, just edit the file and click **Reset**. If the edited file fails to
parse or validate, the current session stays intact and **Controls** displays
the error.

## Replaying prompts from a log

The log header saves `prompt_file`, `prompts` (the full set of templates used),
and `system_prompt` (the rendered result). The `prompts` object is itself a
valid prompt file, so you can extract and replay it directly:

```sh
jq 'select(.type == "header") | .prompts' logs/<run>.jsonl > replay.json
./build/dev/pig-pen-headless --model YOUR_MODEL --prompts replay.json
```

See [Logs](logs.md#header) for the full header schema.

## Scenario flags

Scenario flags only choose *which* template section gets selected—Pig Pen
doesn't inspect your wording. If you paste the reward table into
`hidden_values`, the model will see it even with `--hidden-values` enabled
(while the simulation and log still track the real values). Keep each section
consistent with the flag that selects it.
