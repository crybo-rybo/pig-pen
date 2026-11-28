# Prompt files

All the text that Pig Pen sends to the model comes from templates: the system
prompt, the automatic turn instruction, and the recovery notices. The
built-in templates are the defaults of `core::PromptTemplates`
(`src/core/prompt_templates.hpp`). A prompt file is a JSON file that replaces
some or all of them. The tool definitions are not templates. Scry derives them
from the reflected tool contract, and a prompt file does not change them.

To use a prompt file, give it to the CLI:

```sh
./build/dev/pig-pen-headless --model YOUR_MODEL --prompts prompts/terse.json
```

In the GUI, type the path in the **Prompt file** field of the **Controls**
panel, or start the GUI with the same `--prompts FILE` option. The
collapsible **System prompt** section shows the rendered system prompt of the
current session. Refer to [GUI](running.md#gui).

## The format

A prompt file is one JSON object. Each key is the name of a template, and each
value is a string. A key that is not in the file keeps its built-in text, so a
file can change only one template. `prompts/terse.json` is an example that
changes only `description` and `turn_instructions`:

```json
{
  "description": "Shorter turn instructions; every other template keeps its built-in text.",
  "turn_instructions": "Turn {turn} of {turn_budget}. Make up to {max_tool_calls} world-tool calls, then summarize in one sentence."
}
```

`prompts/default.json` contains all the built-in templates. A test makes sure
that it is the same as the compiled defaults. Copy it to start a new variant.

These are errors, and Pig Pen does not start the episode:

- a key that is not a template name (so a typo is not ignored)
- a value that is not a string
- a file that is not valid JSON, or that Pig Pen cannot read
- a placeholder that the template cannot use, or a brace that is not escaped

Each line of the error starts with the file path, and names the field. For
example:

```
option error: my.json: $ contains unknown member "turn_instruction"
option error: my.json: prompts.limits: unknown placeholder {turn}; allowed: spawn_x, spawn_y, turn_budget, max_tool_rounds, max_tool_calls
```

The CLI stops with exit code 2 for a prompt-file error. `Session::create` does
the same validation, so templates that code builds are also checked.

## Templates and placeholders

`{name}` inserts a value. `{{` and `}}` are literal braces. Every other `{` or
`}` is an error. Positional `{}` is not allowed.

| template | used for |
|---|---|
| `description` | Free text for the author. Pig Pen never sends it to the model. |
| `system` | Assembles the sections below into the system prompt. |
| `embodiment`, `coordinates`, `world_tools`, `limits` | System prompt sections. |
| `known_values` / `hidden_values` | The item values section. `--hidden-values` selects `hidden_values`. |
| `transparent_look` / `opaque_look` | The look section. `--opaque-look` selects `opaque_look`. |
| `reward_feedback` / `withheld_feedback` | The feedback section. `--no-reward-feedback` selects `withheld_feedback`. |
| `turn_instructions` | The automatic instruction of each turn. |
| `zero_tool_correction` | Added after a turn without a decoded world-tool call. |
| `round_limit_notice` | Added after a turn whose round limit dropped calls. |
| `guidance_header` | Comes before the human guidance. |

These placeholders are available in every template except `description` and
`guidance_header`:

| name | value |
|---|---|
| `spawn_x`, `spawn_y` | the start position of the blob |
| `turn_budget` | the turn budget (`--turns`) |
| `max_tool_rounds` | the tool rounds for each turn (`--max-tool-rounds`) |
| `max_tool_calls` | the world-tool request limit for each turn (4) |

Some templates have more placeholders:

| template | more placeholders |
|---|---|
| `system` | `embodiment`, `coordinates`, `world_tools`, `item_values`, `look`, `feedback`, `limits`: each section, already rendered |
| `turn_instructions`, `zero_tool_correction` | `turn`, `turns_remaining` (`turn_budget - turn`) |
| `round_limit_notice` | `turn`, `turns_remaining`, `unexecuted_tool_calls` |
| `description`, `guidance_header` | none. A placeholder in them is an error. |

## Assembly

Pig Pen renders each system prompt section with its placeholders first. Then
the `system` template inserts the finished sections. Pig Pen does not scan the
section text again, so `{{` in a section becomes `{` in the system prompt and
stays `{`. The default `system` is:

```
{embodiment}\n{coordinates}\n{world_tools}\n{item_values}\n{look}\n{feedback}\n{limits}\n
```

A custom `system` can put the sections in a different order, or leave some
out.

Pig Pen assembles each turn prompt in this fixed order:

1. `turn_instructions`
2. `zero_tool_correction`, if the previous turn had no decoded world-tool call
3. `round_limit_notice`, if the round limit dropped calls in the previous turn
4. `guidance_header` and the human guidance, if there is guidance

Pig Pen never expands human guidance as a template. If you type `{turn}` as
guidance, the model gets `{turn}`.

## Iterate on a prompt

Pig Pen reads the prompt file each time it creates a session. To try a change,
do these steps:

1. Copy `prompts/default.json` to a new file, and edit it.
2. Start a run with `--prompts` and the new file.
3. Read `user_message` in the `turn` records of the log, and `system_prompt`
   in the header. Edit the file again, and start a new run.

In the GUI, a new run is one push of **Reset**. Reset reads the file again, so
the next episode uses the edited text. If the edited file does not load, the
current session stays, and the **Controls** panel shows the error.

## Get the prompts of a log

The log header records `prompt_file`, `prompts` (all the templates that the
run used), and `system_prompt` (the rendered text). The `prompts` object is a
valid prompt file. To run the same prompts again, use these commands:

```sh
jq 'select(.type == "header") | .prompts' logs/<run>.jsonl > replay.json
./build/dev/pig-pen-headless --model YOUR_MODEL --prompts replay.json
```

For the header format, refer to [Logs](logs.md#header).

## Scenario flags

The three scenario flags select sections, but the author writes the text of
each section. Pig Pen does not check what the text says. If you write the
reward table into `hidden_values`, the `--hidden-values` experiment is not
valid. The world, the score, and the log still record the true values. It is
your job to keep each section true to the flag that selects it.
