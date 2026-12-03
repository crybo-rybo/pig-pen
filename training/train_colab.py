#!/usr/bin/env python3
"""End-to-end SFT -> DPO -> GGUF training script for Pig Pen on Google Colab (Unsloth + TRL)."""

from __future__ import annotations

import argparse
import gc
import json
import os
import pathlib
import time


def parse_args() -> argparse.Namespace:
    ap = argparse.ArgumentParser()
    ap.add_argument("--base-model", default="Qwen/Qwen2.5-3B-Instruct")
    ap.add_argument("--dataset-repo", default="rybo-jawn/pig-pen-dataset")
    ap.add_argument("--dataset-prefix", default="")
    ap.add_argument("--extra-sft-file", default="")
    ap.add_argument("--output-dir", default="/content/pigpen_out")
    ap.add_argument("--max-seq-length", type=int, default=8192)
    ap.add_argument("--sft-episodes", type=int, default=600)
    ap.add_argument("--sft-epochs", type=float, default=2.0)
    ap.add_argument("--sft-lr", type=float, default=2e-4)
    ap.add_argument("--batch-size", type=int, default=1)
    ap.add_argument("--grad-accum", type=int, default=8)
    ap.add_argument("--bf16-lora", action="store_true")
    ap.add_argument("--use-rslora", action="store_true")
    ap.add_argument("--dpo-pairs", type=int, default=800)
    ap.add_argument("--dpo-max-prompt-tokens", type=int, default=4096)
    ap.add_argument("--dpo-lr", type=float, default=5e-6)
    ap.add_argument("--dpo-beta", type=float, default=0.1)
    ap.add_argument("--lora-r", type=int, default=32)
    ap.add_argument("--gguf-quant", default="q8_0")
    ap.add_argument("--gguf-name", default="")
    ap.add_argument("--skip-dpo", action="store_true")
    ap.add_argument("--hf-push-repo", default="")
    return ap.parse_args()


def normalize_messages(messages: list[dict]) -> list[dict]:
    """Parse JSON-encoded tool_call arguments into dicts for Qwen2.5 chat_template."""
    out = []
    for msg in messages:
        m = dict(msg)
        if "tool_calls" in m and m["tool_calls"]:
            tcs = []
            for tc in m["tool_calls"]:
                fn = dict(tc["function"])
                if isinstance(fn.get("arguments"), str):
                    fn["arguments"] = json.loads(fn["arguments"])
                tcs.append({**tc, "function": fn})
            m["tool_calls"] = tcs
        out.append(m)
    return out


def load_jsonl(path: pathlib.Path, limit: int | None = None) -> list[dict]:
    rows = []
    with path.open() as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            rows.append(json.loads(line))
            if limit is not None and len(rows) >= limit:
                break
    return rows


def render_ollama_qwen25(
    messages: list[dict],
    tools: list[dict],
    add_generation_prompt: bool = False,
) -> str:
    """Render messages byte-for-byte identically to Ollama's native qwen2.5 template.

    Matching Ollama's template verbatim eliminates multi-turn history drift and
    prevents tool-call parser errors at inference time.
    """
    parts: list[str] = []
    sys_content = ""
    start_idx = 0
    if messages and messages[0]["role"] == "system":
        sys_content = messages[0]["content"]
        start_idx = 1

    # System + tools block
    sys_block = "<|im_start|>system"
    if sys_content:
        sys_block += "\n" + sys_content
    if tools:
        tool_lines = "\n".join(
            '{"type": "function", "function": '
            + json.dumps(t["function"], separators=(",", ":"))
            + "}"
            for t in tools
        )
        sys_block += (
            "\n\n# Tools\n\n"
            "You may call one or more functions to assist with the user query.\n\n"
            "You are provided with function signatures within <tools></tools> XML tags:\n"
            "<tools>\n"
            f"{tool_lines}\n"
            "</tools>\n\n"
            "For each function call, return a json object with function name and arguments within <tool_call></tool_call> XML tags:\n"
            "<tool_call>\n"
            '{"name": <function-name>, "arguments": <args-json-object>}\n'
            "</tool_call>"
        )
    sys_block += "<|im_end|>\n"
    parts.append(sys_block)

    for msg in messages[start_idx:]:
        role = msg["role"]
        if role == "user":
            parts.append(f"<|im_start|>user\n{msg['content']}<|im_end|>\n")
        elif role == "assistant":
            content = msg.get("content") or ""
            tcs = msg.get("tool_calls") or []
            if content:
                parts.append(f"<|im_start|>assistant\n{content}<|im_end|>\n")
            elif tcs:
                lines = []
                for tc in tcs:
                    fn = tc["function"]
                    args_obj = fn["arguments"]
                    if isinstance(args_obj, str):
                        args_obj = json.loads(args_obj)
                    args_str = json.dumps(args_obj, separators=(",", ":"), sort_keys=True)
                    lines.append(f'{{"name": "{fn["name"]}", "arguments": {args_str}}}')
                joined = "\n".join(lines)
                parts.append(
                    f"<|im_start|>assistant\n<tool_call>\n{joined}\n</tool_call><|im_end|>\n"
                )
        elif role == "tool":
            parts.append(
                f"<|im_start|>user\n<tool_response>\n{msg['content']}\n</tool_response><|im_end|>\n"
            )

    if add_generation_prompt:
        parts.append("<|im_start|>assistant\n")
    return "".join(parts)


def render_sft_example(tokenizer, row: dict) -> str:
    del tokenizer
    return render_ollama_qwen25(
        row["messages"],
        tools=row["tools"],
        add_generation_prompt=False,
    )


def render_dpo_example(tokenizer, row: dict) -> dict[str, str]:
    del tokenizer
    prompt_text = render_ollama_qwen25(
        row["prompt"],
        tools=row["tools"],
        add_generation_prompt=True,
    )
    full_chosen = render_ollama_qwen25(
        row["prompt"] + row["chosen"],
        tools=row["tools"],
        add_generation_prompt=False,
    )
    full_rejected = render_ollama_qwen25(
        row["prompt"] + row["rejected"],
        tools=row["tools"],
        add_generation_prompt=False,
    )
    assert full_chosen.startswith(prompt_text), "chosen did not share exact prompt prefix"
    assert full_rejected.startswith(prompt_text), "rejected did not share exact prompt prefix"
    return {
        "prompt": prompt_text,
        "chosen": full_chosen[len(prompt_text) :],
        "rejected": full_rejected[len(prompt_text) :],
    }


def main() -> int:
    args = parse_args()
    t_start = time.time()
    out_dir = pathlib.Path(args.output_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    # Import unsloth VERY FIRST so it applies all Triton/TRL patches cleanly.
    import unsloth  # noqa: F401
    import torch
    from datasets import Dataset
    from huggingface_hub import HfApi, hf_hub_download
    from unsloth import FastLanguageModel, PatchDPOTrainer, is_bfloat16_supported
    from unsloth.chat_templates import train_on_responses_only
    from trl import DPOConfig, DPOTrainer, SFTConfig, SFTTrainer

    print(f"GPU: {torch.cuda.get_device_name(0)} | VRAM: {torch.cuda.get_device_properties(0).total_memory / 1e9:.1f} GB")
    prefix = f"{args.dataset_prefix.strip('/')}/" if args.dataset_prefix.strip("/") else ""
    print(f"Downloading datasets from {args.dataset_repo} (prefix='{prefix}')...")
    sft_train_file = pathlib.Path(
        hf_hub_download(args.dataset_repo, f"{prefix}sft_train.jsonl", repo_type="dataset")
    )
    sft_val_file = pathlib.Path(
        hf_hub_download(args.dataset_repo, f"{prefix}sft_val.jsonl", repo_type="dataset")
    )
    dpo_train_file = pathlib.Path(
        hf_hub_download(args.dataset_repo, f"{prefix}dpo_train.jsonl", repo_type="dataset")
    )

    sft_train_raw = load_jsonl(sft_train_file, limit=args.sft_episodes)
    if args.extra_sft_file:
        extra_rows = load_jsonl(pathlib.Path(args.extra_sft_file))
        print(f"Mixing in {len(extra_rows)} extra on-policy DAgger rows from {args.extra_sft_file}")
        sft_train_raw = sft_train_raw + extra_rows
    sft_val_raw = load_jsonl(sft_val_file, limit=50)
    print(f"Loaded SFT train={len(sft_train_raw)}, val={len(sft_val_raw)}")

    # ------------------------------------------------------------------
    # STAGE 1: LoRA SFT (BF16 or 4-bit) with assistant-only loss masking
    # ------------------------------------------------------------------
    load_4bit = not args.bf16_lora
    print(f"\n=== STAGE 1: SFT on {args.base_model} (load_in_4bit={load_4bit}, r={args.lora_r}, rslora={args.use_rslora}) ===")
    model, tokenizer = FastLanguageModel.from_pretrained(
        model_name=args.base_model,
        max_seq_length=args.max_seq_length,
        dtype=torch.bfloat16 if args.bf16_lora else None,
        load_in_4bit=load_4bit,
    )
    model = FastLanguageModel.get_peft_model(
        model,
        r=args.lora_r,
        target_modules=[
            "q_proj",
            "k_proj",
            "v_proj",
            "o_proj",
            "gate_proj",
            "up_proj",
            "down_proj",
        ],
        lora_alpha=args.lora_r,
        lora_dropout=0,
        bias="none",
        use_gradient_checkpointing="unsloth",
        use_rslora=args.use_rslora,
        random_state=42,
    )

    sft_train_texts = [render_sft_example(tokenizer, r) for r in sft_train_raw]
    # Optional per-row prefix masking for DAgger recovery rows: compute exact
    # token boundary before `supervise_from_msg_idx` so student mistake turns
    # NEVER get supervised!
    sft_mask_prefix_tokens = []
    for r in sft_train_raw:
        k = r.get("supervise_from_msg_idx")
        if k is not None and k > 0:
            prefix_txt = render_ollama_qwen25(
                r["messages"][:k], tools=r["tools"], add_generation_prompt=False
            )
            sft_mask_prefix_tokens.append(len(tokenizer.encode(prefix_txt, add_special_tokens=False)))
        else:
            sft_mask_prefix_tokens.append(0)
    sft_val_texts = [render_sft_example(tokenizer, r) for r in sft_val_raw]

    # Measure token lengths & inspect rendered chat template on sample 0.
    sample_lens = [len(tokenizer.encode(t, add_special_tokens=False)) for t in sft_train_texts[:50]]
    print(
        f"SFT token lengths (first 50): min={min(sample_lens)}, "
        f"avg={sum(sample_lens)/len(sample_lens):.0f}, max={max(sample_lens)}"
    )
    print("\n--- SAMPLE RENDERED TEMPLATE (first 1800 chars) ---")
    print(sft_train_texts[0][:1800])
    print("--- END SAMPLE ---\n")

    train_ds = Dataset.from_dict({"text": sft_train_texts})
    val_ds = Dataset.from_dict({"text": sft_val_texts})

    sft_config = SFTConfig(
        output_dir=str(out_dir / "sft_ckpt"),
        dataset_text_field="text",
        max_length=args.max_seq_length,
        per_device_train_batch_size=args.batch_size,
        per_device_eval_batch_size=args.batch_size,
        gradient_accumulation_steps=args.grad_accum,
        num_train_epochs=args.sft_epochs,
        learning_rate=args.sft_lr,
        warmup_steps=10,
        lr_scheduler_type="cosine",
        logging_steps=10,
        eval_strategy="steps",
        eval_steps=50,
        save_strategy="no",
        optim="adamw_torch" if args.bf16_lora else "adamw_8bit",
        weight_decay=0.01,
        bf16=is_bfloat16_supported(),
        fp16=not is_bfloat16_supported(),
        seed=42,
        report_to="none",
        packing=False,
    )

    sft_trainer = SFTTrainer(
        model=model,
        processing_class=tokenizer,
        train_dataset=train_ds,
        eval_dataset=val_ds,
        args=sft_config,
    )
    sft_trainer = train_on_responses_only(
        sft_trainer,
        instruction_part="<|im_start|>user\n",
        response_part="<|im_start|>assistant\n",
    )

    # Apply per-row DAgger prefix masking if any extra recovery rows are present.
    if any(n > 0 for n in sft_mask_prefix_tokens):
        def _mask_dagger_prefix(example, idx):
            cut = sft_mask_prefix_tokens[idx]
            if cut > 0:
                labels = list(example["labels"])
                for j in range(min(cut, len(labels))):
                    labels[j] = -100
                example["labels"] = labels
            return example

        sft_trainer.train_dataset = sft_trainer.train_dataset.map(
            _mask_dagger_prefix, with_indices=True
        )
        print(f"Applied DAgger prefix loss-masking to {sum(1 for x in sft_mask_prefix_tokens if x > 0)} recovery rows.")

    # Sanity check assistant-only loss masking on sample 0.
    ex0 = sft_trainer.train_dataset[0]
    n_total = len(ex0["labels"])
    n_train = sum(1 for x in ex0["labels"] if x != -100)
    print(f"Loss mask sanity check: {n_train}/{n_total} tokens supervised ({100.0 * n_train / n_total:.1f}%)")
    assert n_train > 0 and n_train < n_total * 0.5, f"Unexpected mask ratio: {n_train}/{n_total}"

    sft_stats = sft_trainer.train()
    print(f"SFT done! train_loss={sft_stats.training_loss:.4f} elapsed={time.time() - t_start:.1f}s")

    # Save SFT LoRA adapter (tiny, instant safety backup) + merged 16-bit checkpoint
    # so DPO uses the EXACT SFT model as its KL reference.
    sft_lora_dir = out_dir / "sft_lora"
    model.save_pretrained(str(sft_lora_dir))
    tokenizer.save_pretrained(str(sft_lora_dir))
    sft_merged_dir = out_dir / "sft_merged_16bit"
    print(f"Saving SFT merged 16-bit checkpoint to {sft_merged_dir}...")
    model.save_pretrained_merged(str(sft_merged_dir), tokenizer, save_method="merged_16bit")

    if args.skip_dpo:
        final_model, final_tokenizer = model, tokenizer
    else:
        # Free Stage 1 VRAM cleanly before loading Stage 2.
        del sft_trainer, model
        gc.collect()
        torch.cuda.empty_cache()

        # ------------------------------------------------------------------
        # STAGE 2: DPO on top of SFT merged checkpoint
        # ------------------------------------------------------------------
        print("\n=== STAGE 2: DPO on SFT-merged checkpoint ===")
        PatchDPOTrainer()

        dpo_raw = load_jsonl(dpo_train_file)
        dpo_formatted = []
        skipped_long = 0
        for r in dpo_raw:
            item = render_dpo_example(tokenizer, r)
            plen = len(tokenizer.encode(item["prompt"], add_special_tokens=False))
            if plen > args.dpo_max_prompt_tokens:
                skipped_long += 1
                continue
            dpo_formatted.append(item)
            if len(dpo_formatted) >= args.dpo_pairs:
                break
        print(
            f"Prepared {len(dpo_formatted)} DPO pairs (skipped {skipped_long} prompts > {args.dpo_max_prompt_tokens} tokens)"
        )
        print("DPO sample chosen:  ", repr(dpo_formatted[0]["chosen"][:200]))
        print("DPO sample rejected:", repr(dpo_formatted[0]["rejected"][:200]))

        dpo_model, dpo_tokenizer = FastLanguageModel.from_pretrained(
            model_name=str(sft_merged_dir),
            max_seq_length=args.dpo_max_prompt_tokens + 512,
            dtype=torch.bfloat16 if args.bf16_lora else None,
            load_in_4bit=not args.bf16_lora,
        )
        dpo_model = FastLanguageModel.get_peft_model(
            dpo_model,
            r=16,
            target_modules=[
                "q_proj",
                "k_proj",
                "v_proj",
                "o_proj",
                "gate_proj",
                "up_proj",
                "down_proj",
            ],
            lora_alpha=16,
            lora_dropout=0,
            bias="none",
            use_gradient_checkpointing="unsloth",
            random_state=42,
        )

        dpo_ds = Dataset.from_list(dpo_formatted)
        dpo_config = DPOConfig(
            output_dir=str(out_dir / "dpo_ckpt"),
            beta=args.dpo_beta,
            per_device_train_batch_size=1,
            gradient_accumulation_steps=8,
            num_train_epochs=1,
            learning_rate=args.dpo_lr,
            warmup_steps=10,
            lr_scheduler_type="cosine",
            logging_steps=10,
            save_strategy="no",
            optim="adamw_8bit",
            max_length=args.dpo_max_prompt_tokens + 512,
            bf16=is_bfloat16_supported(),
            fp16=not is_bfloat16_supported(),
            seed=42,
            report_to="none",
        )
        dpo_trainer = DPOTrainer(
            model=dpo_model,
            ref_model=None,
            processing_class=dpo_tokenizer,
            train_dataset=dpo_ds,
            args=dpo_config,
        )
        dpo_stats = dpo_trainer.train()
        print(f"DPO done! train_loss={dpo_stats.training_loss:.4f} elapsed={time.time() - t_start:.1f}s")
        dpo_lora_dir = out_dir / "dpo_lora"
        dpo_model.save_pretrained(str(dpo_lora_dir))
        dpo_tokenizer.save_pretrained(str(dpo_lora_dir))
        final_model, final_tokenizer = dpo_model, dpo_tokenizer

    # ------------------------------------------------------------------
    # STAGE 3: Export GGUF (and optionally push to Hugging Face)
    # Note: Keep sft_merged_dir intact until AFTER save_pretrained_gguf!
    # ------------------------------------------------------------------
    gguf_dir = out_dir / "gguf"
    print(f"\n=== STAGE 3: Exporting GGUF ({args.gguf_quant}) to {gguf_dir} ===")
    final_model.save_pretrained_gguf(
        str(gguf_dir),
        final_tokenizer,
        quantization_method=args.gguf_quant,
    )

    gguf_files = sorted(out_dir.rglob("*.gguf")) + sorted(
        pathlib.Path(".").glob("*.gguf")
    )
    # Deduplicate while preserving order
    seen = set()
    unique_ggufs = []
    for p in gguf_files:
        rp = p.resolve()
        if rp not in seen:
            seen.add(rp)
            unique_ggufs.append(rp)
    gguf_files = unique_ggufs
    print("Exported GGUF files:", [str(p) for p in gguf_files])

    if args.hf_push_repo and gguf_files:
        token = os.environ.get("HF_TOKEN")
        api = HfApi(token=token)
        api.create_repo(args.hf_push_repo, repo_type="model", exist_ok=True)
        for p in gguf_files:
            remote_name = args.gguf_name if (args.gguf_name and len(gguf_files) == 1) else p.name
            print(f"Uploading {p.name} ({p.stat().st_size / 1e9:.2f} GB) as {remote_name} to {args.hf_push_repo}...")
            api.upload_file(
                path_or_fileobj=str(p),
                path_in_repo=remote_name,
                repo_id=args.hf_push_repo,
                repo_type="model",
            )
        print(f"Uploaded to https://huggingface.co/{args.hf_push_repo}")

    print(f"\nALL DONE in {(time.time() - t_start) / 60.0:.1f} min!")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
