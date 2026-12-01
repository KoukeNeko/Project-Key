#!/usr/bin/env python3
"""Trains a character-level GPT-2 on prepare.py's output.

Usage: train.py <data dir> <out dir> --size tiny|small|medium [--epochs N]
                [--margin-loss W] [--distill-teacher DIR]

Saves a model and tokenizer that transformers' Auto classes load, so
tools/corpus-evaluator/rerank.py can score with it. The tokenizer is
BertTokenizerFast on prepare.py's vocabulary: it splits Han text into single
characters and wraps each text in [CLS] ... [SEP], as the training data is.
"""
import argparse
import math
import time

import numpy as np
import torch
import torch.nn.functional as F
from transformers import BertTokenizerFast, GPT2Config, GPT2LMHeadModel

SIZES = {
    "tiny": dict(n_embd=256, n_layer=4, n_head=4),
    "small": dict(n_embd=384, n_layer=6, n_head=6),
    "medium": dict(n_embd=512, n_layer=8, n_head=8),
}
CONTEXT = 64  # evaluation sentences are 5 to 16 characters
BATCH = 256   # 512 needs 15 GiB of logits and gradients, past a 12 GB card
PEAK_LR, WARMUP = 1e-3, 1000
VALID_BATCHES = 50
DEFAULT_MARGIN = 1.0
DEFAULT_DISTILL_TEMP = 2.0


def sample_batches(data, generator, device):
    starts = torch.randint(len(data) - CONTEXT, (BATCH,), generator=generator).numpy()
    return torch.from_numpy(np.stack([data[s:s + CONTEXT] for s in starts]).astype(np.int64)).to(device)


def compute_margin_loss(logits, labels, margin=DEFAULT_MARGIN):
    """Contrastive top-hard-negative ranking margin loss on next-token logits.

    Pushes the gold next-character logit above the strongest competing character
    logit by at least `margin`, directly sharpening homophone / confuser separation.
    """
    shift_logits = logits[:, :-1, :].contiguous()
    shift_labels = labels[:, 1:].contiguous()
    gold_logits = shift_logits.gather(-1, shift_labels.unsqueeze(-1)).squeeze(-1)
    masked = shift_logits.scatter(-1, shift_labels.unsqueeze(-1), float("-inf"))
    hardest_neg = masked.max(dim=-1).values
    return F.relu(margin - (gold_logits - hardest_neg)).mean()


def compute_distill_loss(student_logits, teacher_logits, temperature=DEFAULT_DISTILL_TEMP):
    """KL divergence soft-label distillation from a larger teacher model."""
    log_p = F.log_softmax(student_logits / temperature, dim=-1)
    q = F.softmax(teacher_logits / temperature, dim=-1)
    return F.kl_div(log_p, q, reduction="batchmean") * (temperature ** 2)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("data")
    parser.add_argument("out")
    parser.add_argument("--size", choices=SIZES, required=True)
    parser.add_argument("--epochs", type=float, default=2)
    parser.add_argument("--margin-loss", type=float, default=0.0, help="weight for contrastive margin ranking loss")
    parser.add_argument("--margin", type=float, default=DEFAULT_MARGIN)
    parser.add_argument("--distill-teacher", help="teacher model directory for KL soft-label distillation")
    parser.add_argument("--distill-alpha", type=float, default=0.5, help="weight of teacher KL loss when distilling")
    parser.add_argument("--distill-temp", type=float, default=DEFAULT_DISTILL_TEMP)
    args = parser.parse_args()

    device = "cuda" if torch.cuda.is_available() else "cpu"
    train = np.memmap(f"{args.data}/train.bin", dtype=np.uint16, mode="r")
    valid = np.memmap(f"{args.data}/valid.bin", dtype=np.uint16, mode="r")
    tokenizer = BertTokenizerFast(f"{args.data}/vocab.txt", do_lower_case=False)
    config = GPT2Config(
        vocab_size=len(tokenizer),
        n_positions=CONTEXT,
        bos_token_id=tokenizer.cls_token_id,
        eos_token_id=tokenizer.sep_token_id,
        pad_token_id=tokenizer.pad_token_id,
        **SIZES[args.size],
    )
    model = GPT2LMHeadModel(config).to(device)
    print(f"{sum(p.numel() for p in model.parameters()) / 1e6:.1f}M parameters")

    teacher = None
    if args.distill_teacher:
        teacher = GPT2LMHeadModel.from_pretrained(args.distill_teacher).to(device).eval()
        for param in teacher.parameters():
            param.requires_grad_(False)
        print(f"distilling from teacher: {args.distill_teacher} (alpha={args.distill_alpha}, T={args.distill_temp})")

    steps = max(1, int(args.epochs * len(train) / (BATCH * CONTEXT)))
    decay = [p for p in model.parameters() if p.dim() >= 2]
    rest = [p for p in model.parameters() if p.dim() < 2]
    optimizer = torch.optim.AdamW(
        [{"params": decay, "weight_decay": 0.1}, {"params": rest, "weight_decay": 0}],
        lr=PEAK_LR,
        betas=(0.9, 0.95),
        fused=(device == "cuda"),
    )
    schedule = torch.optim.lr_scheduler.LambdaLR(
        optimizer,
        lambda step: min(1, (step + 1) / WARMUP) * (0.1 + 0.45 * (1 + math.cos(math.pi * min(1, step / steps)))),
    )
    generator, fixed = torch.Generator().manual_seed(0), torch.Generator()

    def validate():
        model.eval()
        fixed.manual_seed(1)
        with torch.no_grad(), torch.autocast(device, dtype=torch.bfloat16, enabled=(device == "cuda")):
            losses = [model(x, labels=x).loss.item() for x in (sample_batches(valid, fixed, device) for _ in range(VALID_BATCHES))]
        model.train()
        return sum(losses) / len(losses)

    started = time.time()
    for step in range(steps):
        x = sample_batches(train, generator, device)
        with torch.autocast(device, dtype=torch.bfloat16, enabled=(device == "cuda")):
            out = model(x, labels=x)
            loss = out.loss
            if args.margin_loss > 0:
                loss = loss + args.margin_loss * compute_margin_loss(out.logits, x, margin=args.margin)
            if teacher is not None:
                with torch.no_grad():
                    teacher_logits = teacher(x).logits
                distill = compute_distill_loss(out.logits, teacher_logits, temperature=args.distill_temp)
                loss = (1.0 - args.distill_alpha) * loss + args.distill_alpha * distill
        loss.backward()
        torch.nn.utils.clip_grad_norm_(model.parameters(), 1.0)
        optimizer.step()
        schedule.step()
        optimizer.zero_grad(set_to_none=True)
        if step % 1000 == 0 or step == steps - 1:
            print(
                f"step {step}/{steps} train {loss.item():.3f} valid {validate():.3f} "
                f"{(time.time() - started) / 60:.1f} min",
                flush=True,
            )
    model.save_pretrained(args.out)
    tokenizer.save_pretrained(args.out)


if __name__ == "__main__":
    main()
