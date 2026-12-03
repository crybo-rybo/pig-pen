#!/usr/bin/env python3
"""Evaluate a local Ollama / OpenAI-compatible model on held-out Pig Pen seeds."""

from __future__ import annotations

import argparse
import json
import pathlib
import subprocess
import sys
import time

DEFAULT_SEEDS = [0, 1, 2, 3, 4, 5, 6, 7, 42, 7466226255199536802]


def analyze_log(path: pathlib.Path) -> dict:
    header = None
    footer = None
    turns = []
    tools = []
    with path.open() as f:
        for line in f:
            rec = json.loads(line)
            t = rec.get("type")
            if t == "header":
                header = rec
            elif t == "turn":
                turns.append(rec)
            elif t == "tool":
                tools.append(rec)
            elif t == "footer":
                footer = rec

    rejected_calls = sum(
        (t.get("scry_tools") or {}).get("rejected_calls", 0) for t in turns
    )
    zero_tool_turns = sum(1 for t in turns if t.get("zero_tool_turn"))
    wall_bumps = sum(
        1 for tc in tools if tc.get("tool") == "move" and not tc.get("result", {}).get("ok", True)
    )
    empty_eats = sum(
        1 for tc in tools if tc.get("tool") == "eat" and not tc.get("result", {}).get("ok", True)
    )
    # Count redundant looks: looking from a position in a direction whose ray was
    # already completely observed by earlier looks/moves.
    observed = {(5, 5)}
    redundant_looks = 0
    wall_looks = 0
    for tc in tools:
        kind = tc.get("tool")
        after = tc.get("after", {})
        x, y = after.get("x", 5), after.get("y", 5)
        if kind == "move":
            observed.add((x, y))
        elif kind == "look":
            d = tc.get("args", {}).get("direction")
            dx, dy = {"north": (0, 1), "south": (0, -1), "east": (1, 0), "west": (-1, 0)}.get(
                d, (0, 0)
            )
            cx, cy = x + dx, y + dy
            if not (0 <= cx < 10 and 0 <= cy < 10):
                wall_looks += 1
            else:
                new_cells = 0
                while 0 <= cx < 10 and 0 <= cy < 10:
                    if (cx, cy) not in observed:
                        new_cells += 1
                        observed.add((cx, cy))
                    cx += dx
                    cy += dy
                if new_cells == 0:
                    redundant_looks += 1

    items_eaten = (footer or {}).get("items_eaten", {})
    return {
        "seed": (header or {}).get("seed"),
        "score": (footer or {}).get("final_score", 0),
        "finish_reason": (footer or {}).get("finish_reason", "unknown"),
        "turns": (footer or {}).get("turns_used", len(turns)),
        "tool_calls": len(tools),
        "truffle": items_eaten.get("truffle", 0),
        "apples": items_eaten.get("apple", 0),
        "berries": items_eaten.get("berry", 0),
        "toadstools": items_eaten.get("toadstool", 0),
        "rejected_calls": rejected_calls,
        "zero_tool_turns": zero_tool_turns,
        "redundant_looks": redundant_looks,
        "wall_looks": wall_looks,
        "wall_bumps": wall_bumps,
        "empty_eats": empty_eats,
        "log_path": str(path),
    }


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--model", required=True)
    ap.add_argument("--binary", default="./build/dev/pig-pen-headless")
    ap.add_argument("--prompts", default="prompts/bonsai-27b.json")
    ap.add_argument("--turns", type=int, default=16)
    ap.add_argument("--temperature", type=float, default=0.0)
    ap.add_argument("--base-url", default="http://127.0.0.1:11434/v1")
    ap.add_argument("--log-dir", default="logs/eval")
    ap.add_argument("--seeds", nargs="*", type=int, default=DEFAULT_SEEDS)
    ap.add_argument("--timeout", type=int, default=120)
    args = ap.parse_args()

    log_dir = pathlib.Path(args.log_dir)
    log_dir.mkdir(parents=True, exist_ok=True)
    results = []

    t0 = time.time()
    for seed in args.seeds:
        cmd = [
            args.binary,
            "--model",
            args.model,
            "--base-url",
            args.base_url,
            "--seed",
            str(seed),
            "--turns",
            str(args.turns),
            "--temperature",
            str(args.temperature),
            "--log-dir",
            str(log_dir),
            "--timeout-seconds",
            str(args.timeout),
        ]
        if args.prompts != "built-in":
            cmd += ["--prompts", args.prompts]
        proc = subprocess.run(cmd, capture_output=True, text=True)
        log_path = None
        for line in proc.stdout.splitlines():
            if line.startswith("log_path="):
                log_path = pathlib.Path(line.split("=", 1)[1].strip().strip('"'))
        if log_path is None or not log_path.exists():
            print(f"seed={seed}: FAILED rc={proc.returncode} stderr={proc.stderr.strip()}", file=sys.stderr)
            continue
        metrics = analyze_log(log_path)
        results.append(metrics)
        print(
            f"seed={seed:<20} score={metrics['score']:3d}/25 "
            f"turns={metrics['turns']:2d} calls={metrics['tool_calls']:2d} "
            f"T={metrics['truffle']} A={metrics['apples']} B={metrics['berries']} X={metrics['toadstools']} "
            f"rej={metrics['rejected_calls']} red_look={metrics['redundant_looks']} "
            f"wall_l={metrics['wall_looks']} wall_m={metrics['wall_bumps']} empty_e={metrics['empty_eats']} "
            f"zero_t={metrics['zero_tool_turns']} [{metrics['finish_reason']}]",
            flush=True,
        )

    if not results:
        return 1

    n = len(results)
    avg = lambda k: sum(r[k] for r in results) / n
    clears = sum(1 for r in results if r["finish_reason"] == "objective_complete")
    print("\n=== SUMMARY ===")
    print(f"Model:           {args.model} ({n} seeds, turns={args.turns}, prompts={args.prompts})")
    print(f"Mean score:      {avg('score'):.2f} / 25.00  (clears: {clears}/{n})")
    print(f"Truffle rate:    {100.0 * avg('truffle'):.1f}%  | Mean apples: {avg('apples'):.2f}/3 | Mean berries: {avg('berries'):.2f}/6 | Mean toadstools: {avg('toadstools'):.2f}")
    print(f"Mean tool calls: {avg('tool_calls'):.1f}  | Mean turns: {avg('turns'):.1f}")
    print(
        f"Errors/ep:       rejected={avg('rejected_calls'):.2f}, redundant_look={avg('redundant_looks'):.2f}, "
        f"wall_look={avg('wall_looks'):.2f}, wall_bump={avg('wall_bumps'):.2f}, "
        f"empty_eat={avg('empty_eats'):.2f}, zero_tool_turns={avg('zero_tool_turns'):.2f}"
    )
    print(f"Elapsed:         {time.time() - t0:.1f}s")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
