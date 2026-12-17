#!/usr/bin/env python3
"""Reproducible synthetic order-flow generator.

Produces the event format read by me_replay / me_bench:
    A,<id>,<B|S>,<L|M>,<price_ticks>,<qty>
    C,<id>

Model (deliberately simple, but shaped like real order flow):
  * A mid price performs a mean-reverting random walk in integer ticks.
  * Limit orders are placed a geometric number of ticks away from the mid,
    so liquidity concentrates near the top of book. A fraction are
    "aggressive" and cross the spread, producing fills and partial fills.
  * Market orders consume liquidity from the top of book.
  * Cancels target a uniformly random order the generator has issued and not
    yet cancelled. Cancel probability scales with the number of such orders
    (up to --p-cancel at --target-live), so the book size is stationary. The generator does not simulate matching, so some cancels
    hit orders that already filled; the engine must reject those cleanly,
    as a real exchange would.
  * Quantities are heavy-tailed (Pareto): many small orders, a few large.

Same --seed and parameters => byte-identical output. Uses only the standard
library so it runs anywhere Python 3.8+ does.
"""

from __future__ import annotations

import argparse
import random
import sys


def generate(args: argparse.Namespace, out) -> dict:
    rng = random.Random(args.seed)
    mid = args.mid
    live: list[int] = []  # ids eligible for cancel (swap-remove for O(1))
    next_id = 1
    counts = {"limit": 0, "market": 0, "cancel": 0}

    out.write(
        f"# gen_orders.py seed={args.seed} events={args.events} mid={args.mid} "
        f"p_cancel={args.p_cancel} target_live={args.target_live} p_market={args.p_market} p_aggressive={args.p_aggressive} "
        f"p_move={args.p_move} reversion={args.reversion} p_geom={args.p_geom} "
        f"max_offset={args.max_offset}\n"
    )
    write = out.write
    for _ in range(args.events):
        # Mean-reverting mid-price walk, one tick at a time. A pure random walk
        # drifts hundreds of ticks over 1M events; because the generator does
        # not see the book, orders left behind by the drift form stale "walls"
        # that absorb all new flow. Pulling the walk back toward the anchor
        # keeps liquidity concentrated near the touch, like a real book.
        if rng.random() < args.p_move:
            p_up = 0.5 - args.reversion * (mid - args.mid)
            p_up = min(max(p_up, 0.05), 0.95)
            mid += 1 if rng.random() < p_up else -1
            mid = max(mid, args.max_offset + 2)

        # Cancel intensity grows with resting size (each live order has a
        # similar chance of being cancelled), which makes the book size
        # stationary instead of growing or draining over the run.
        p_cancel = args.p_cancel * min(1.0, len(live) / args.target_live)
        u = rng.random()
        if u < p_cancel and live:
            i = rng.randrange(len(live))
            live[i], live[-1] = live[-1], live[i]
            write(f"C,{live.pop()}\n")
            counts["cancel"] += 1
            continue

        side = "B" if rng.random() < 0.5 else "S"
        qty = min(int(rng.paretovariate(1.5) * 10), 1000)
        oid = next_id
        next_id += 1

        if u < p_cancel + args.p_market:
            write(f"A,{oid},{side},M,0,{qty}\n")
            counts["market"] += 1
            continue

        # Geometric distance from mid: P(k) ~ (1-p)^k * p, capped.
        offset = 0
        while offset < args.max_offset and rng.random() > args.p_geom:
            offset += 1
        if rng.random() < args.p_aggressive:
            offset = -rng.randint(1, 3)  # cross the spread
        price = mid - 1 - offset if side == "B" else mid + 1 + offset
        write(f"A,{oid},{side},L,{price},{qty}\n")
        live.append(oid)
        counts["limit"] += 1

    return counts


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("-n", "--events", type=int, default=1_000_000)
    p.add_argument("-s", "--seed", type=int, default=42)
    p.add_argument("-o", "--output", default="-", help="output path, '-' for stdout")
    p.add_argument("--mid", type=int, default=10_000, help="starting mid price in ticks")
    p.add_argument("--p-cancel", type=float, default=0.60, help="max cancel probability")
    p.add_argument("--target-live", type=int, default=10_000,
                   help="issued-and-uncancelled orders at which cancel prob. reaches max")
    p.add_argument("--p-market", type=float, default=0.05)
    p.add_argument("--p-aggressive", type=float, default=0.10, help="share of limits that cross")
    p.add_argument("--p-move", type=float, default=0.05, help="per-event prob. mid moves 1 tick")
    p.add_argument("--reversion", type=float, default=0.02,
                   help="pull of the mid back toward --mid per tick of distance")
    p.add_argument("--p-geom", type=float, default=0.25, help="geometric parameter for depth")
    p.add_argument("--max-offset", type=int, default=50)
    args = p.parse_args()

    if args.output == "-":
        counts = generate(args, sys.stdout)
    else:
        with open(args.output, "w", newline="\n") as f:
            counts = generate(args, f)
    print(f"wrote {args.events} events {counts}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
