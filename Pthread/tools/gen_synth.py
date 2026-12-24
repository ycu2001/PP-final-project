#!/usr/bin/env python3
"""Reproducible synthetic two-pin global-routing instances (same format as testcase/).

Each net's bounding box has width |dx| and height |dy| drawn independently:
  uniform : integers in [lmin, lmax]
  powerlaw: P(L) ~ L^-alpha on [lmin, lmax] (many short nets, few long ones,
            like the public cases)
A fraction --straight of nets is made straight (dx = 0 or dy = 0).

Capacity is either given (--cap H V) or derived from a target congestion
density d = (average edge demand of the nets) / capacity  (--density d).

Example:
  python3 tools/gen_synth.py --grid 512 512 --nets 20000 --len 32 64 --density 0.6 \
      --seed 1 -o /tmp/synth.txt
"""
import argparse
import math
import random
import sys


def sample_len(rng, dist, lmin, lmax, alpha):
    if dist == "uniform" or lmin == lmax:
        return rng.randint(lmin, lmax)
    # Inverse-CDF sampling of a continuous power law, rounded down.
    u = rng.random()
    a = 1.0 - alpha
    lo, hi = float(lmin), float(lmax) + 1.0
    x = (lo ** a + u * (hi ** a - lo ** a)) ** (1.0 / a)
    return min(lmax, max(lmin, int(x)))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--grid", type=int, nargs=2, metavar=("W", "H"), required=True)
    ap.add_argument("--nets", type=int, required=True)
    ap.add_argument("--len", type=int, nargs=2, metavar=("LMIN", "LMAX"), required=True,
                    help="range of the bounding-box width and height of a net")
    ap.add_argument("--dist", choices=["uniform", "powerlaw"], default="uniform")
    ap.add_argument("--alpha", type=float, default=2.0, help="power-law exponent")
    ap.add_argument("--straight", type=float, default=0.0, help="fraction of straight nets")
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--cap", type=int, nargs=2, metavar=("HCAP", "VCAP"))
    g.add_argument("--density", type=float, help="average demand / capacity")
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("-o", "--output", default="-")
    args = ap.parse_args()

    W, H = args.grid
    lmin, lmax = args.len
    if not (1 <= lmin <= lmax) or lmax >= min(W, H):
        sys.exit("need 1 <= LMIN <= LMAX < min(W, H)")
    rng = random.Random(args.seed)

    nets = []
    sum_dx = sum_dy = 0
    for _ in range(args.nets):
        dx = sample_len(rng, args.dist, lmin, lmax, args.alpha)
        dy = sample_len(rng, args.dist, lmin, lmax, args.alpha)
        if rng.random() < args.straight:
            if rng.random() < 0.5:
                dx = 0
            else:
                dy = 0
        x1 = rng.randint(0, W - 1 - dx)
        y1 = rng.randint(0, H - 1 - dy)
        x2, y2 = x1 + dx, y1 + dy
        if rng.random() < 0.5:  # random orientation of the pin pair
            x1, x2 = x2, x1
        if rng.random() < 0.5:
            y1, y2 = y2, y1
        nets.append((x1, y1, x2, y2))
        sum_dx += dx
        sum_dy += dy

    if args.cap:
        hcap, vcap = args.cap
    else:
        h_demand = sum_dx / (H * (W - 1))
        v_demand = sum_dy / ((H - 1) * W)
        hcap = max(1, math.ceil(h_demand / args.density))
        vcap = max(1, math.ceil(v_demand / args.density))

    out = sys.stdout if args.output == "-" else open(args.output, "w")
    w = out.write
    w(f"Grid {W} {H}\nCapacity {hcap} {vcap}\n\nNumNets {len(nets)}\n")
    pin = 1
    lines = []
    for i, (x1, y1, x2, y2) in enumerate(nets, 1):
        lines.append(f"Net N{i} 2\nPin P{pin} {x1} {y1}\nPin P{pin + 1} {x2} {y2}\n")
        pin += 2
        if len(lines) >= 10000:
            w("".join(lines))
            lines.clear()
    w("".join(lines))
    if out is not sys.stdout:
        out.close()
    print(f"generated {len(nets)} nets, grid {W}x{H}, capacity {hcap} {vcap}", file=sys.stderr)


if __name__ == "__main__":
    main()
