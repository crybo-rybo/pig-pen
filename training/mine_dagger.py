#!/usr/bin/env python3
"""Mine on-policy DAgger recovery trajectories from real Pig Pen rollout logs."""

from __future__ import annotations

import argparse
import json
import pathlib
import subprocess


def parse_log(path: pathlib.Path) -> tuple[dict, list[dict], list[dict], dict]:
    header, footer = {}, {}
    turns, tools = [], []
    with path.open() as f:
        for line in f:
            r = json.loads(line)
            t = r.get("type")
            if t == "header":
                header = r
            elif t == "turn":
                turns.append(r)
            elif t == "tool":
                tools.append(r)
            elif t == "footer":
                footer = r
    return header, turns, tools, footer


def find_first_bad_turn(turns: list[dict], tools: list[dict]) -> int:
    """Return the 1-based turn number of the first slip:
    - error / zero-tool / rejected call / wall bump / empty eat / toadstool eat
    - redundant look or wall look
    - dropping a seen positive item from the assistant's Targets:[...] scratchpad
    - prematurely declaring Phase:DONE while Eaten < 10/10
    """
    by_turn: dict[int, list[dict]] = {}
    for tc in tools:
        by_turn.setdefault(tc["turn"], []).append(tc)

    observed = {(5, 5)}
    seen_pos: set[tuple[int, int]] = set()
    eaten_pos: set[tuple[int, int]] = set()

    for t in turns:
        tn = t["turn"]
        rej = (t.get("scry_tools") or {}).get("rejected_calls", 0)
        if t.get("status") != "completed" or t.get("zero_tool_turn") or rej > 0:
            return tn
        for tc in by_turn.get(tn, []):
            kind = tc["tool"]
            res = tc["result"]
            x, y = tc["after"]["x"], tc["after"]["y"]
            if kind == "move":
                if not res.get("ok", True):
                    return tn
                observed.add((x, y))
                ih = res.get("item_here")
                if ih and ih != "toadstool":
                    seen_pos.add((x, y))
            elif kind == "eat":
                if not res.get("ok", True) or res.get("ate") == "toadstool":
                    return tn
                eaten_pos.add((x, y))
            elif kind == "look":
                d = tc["args"].get("direction")
                dx, dy = {"north": (0, 1), "south": (0, -1), "east": (1, 0), "west": (-1, 0)}.get(
                    d, (0, 0)
                )
                cx, cy = x + dx, y + dy
                if not (0 <= cx < 10 and 0 <= cy < 10):
                    return tn
                new_cells = 0
                while 0 <= cx < 10 and 0 <= cy < 10:
                    if (cx, cy) not in observed:
                        new_cells += 1
                        observed.add((cx, cy))
                    cx += dx
                    cy += dy
                for it in res.get("items", []):
                    if it["item"] != "toadstool":
                        seen_pos.add((it["position"]["x"], it["position"]["y"]))
                if new_cells == 0:
                    return tn
        # Check status scratchpad for dropped seen targets or premature Phase:DONE!
        txt = t.get("assistant_text") or ""
        remaining_seen = seen_pos - eaten_pos
        if "Phase:DONE" in txt and len(eaten_pos) < 10:
            return tn
        for (px, py) in remaining_seen:
            if f"@({px},{py})" not in txt:
                return tn
    return max(1, min(len(turns), 10))


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--log-dir", required=True)
    ap.add_argument("--prompts", default="prompts/minimal.json")
    ap.add_argument("--datagen", default="./build/dev/pig-pen-datagen")
    ap.add_argument("--out-jsonl", default="data/canonical/dagger_recovery.jsonl")
    ap.add_argument("--spec-file", default="data/canonical/dagger_spec.txt")
    args = ap.parse_args()

    log_dir = pathlib.Path(args.log_dir)
    spec_lines: list[str] = []
    mined = 0
    perfect = 0

    for path in sorted(log_dir.glob("*.jsonl")):
        header, turns, tools, footer = parse_log(path)
        if not header or not footer:
            continue
        score = footer.get("final_score", 0)
        finish_reason = footer.get("finish_reason", "")
        if score == 25 and finish_reason == "objective_complete":
            perfect += 1
            continue

        seed = header["seed"]
        turn_budget = header["scenario"]["turn_budget"]
        bad_turn = find_first_bad_turn(turns, tools)
        # Keep the prefix THROUGH the bad turn (so the model sees the exact
        # wall/empty-eat/slip state it created!) and let the Canonical Expert
        # recover cleanly starting on bad_turn + 1!
        # Also emit a second recovery example cutting right BEFORE bad_turn so
        # the model learns not to make the mistake in the first place!
        by_turn: dict[int, list[dict]] = {}
        for tc in tools:
            by_turn.setdefault(tc["turn"], []).append(tc)

        for cut_turn in sorted({max(1, bad_turn - 1), min(bad_turn, max(1, turn_budget - 4))}):
            spec_lines.append(f"EPISODE {seed} {turn_budget}")
            for t in turns:
                tn = t["turn"]
                if tn > cut_turn:
                    break
                if t.get("status") != "completed":
                    break
                spec_lines.append(f"TURN {tn}")
                for tc in by_turn.get(tn, []):
                    kind = tc["tool"]
                    rnd = tc.get("round", 1)
                    if kind == "eat":
                        spec_lines.append(f"CALL {rnd} eat")
                    else:
                        d = tc["args"].get("direction", "north")
                        spec_lines.append(f"CALL {rnd} {kind} {d}")
                txt = (t.get("assistant_text") or "").replace("\n", " ").strip()
                if not txt:
                    txt = "Pos:(5,5) Score:0 Eaten:0/10 | Phase:GOTO_EAST | Targets:[] | Next:recover"
                spec_lines.append(f"TEXT {txt}")
            mined += 1

    spec_path = pathlib.Path(args.spec_file)
    spec_path.parent.mkdir(parents=True, exist_ok=True)
    spec_path.write_text("\n".join(spec_lines) + "\n")
    print(f"Scanned logs in {log_dir}: {perfect} already 25/25, mined {mined} DAgger specs -> {spec_path}")
    if mined == 0:
        pathlib.Path(args.out_jsonl).write_text("")
        return 0

    subprocess.run(
        [
            args.datagen,
            "--prompts",
            args.prompts,
            "--recover-spec",
            str(spec_path),
            "--recover-out",
            args.out_jsonl,
        ],
        check=True,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
