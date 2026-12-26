#!/usr/bin/env python3
"""Tools for balanced k-way partitioning optimisation problems
(LogicPot 'ring' family and similar make.fun scored problems).

Subcommands:
  convert  instance.json -> edges.txt (+ prints solver parameters)
  verify   independently recompute score/validity of a solution file
  stats    instance structure summary (density, weights, degrees)

Instance JSON format (LogicPot): {"ringers": N, "rounds": K, "per_round": CAP,
"quarrels": [[u, v, w], ...], "better": "lower", ...}
Solution format: whitespace-separated part id (0..K-1) per node, one line.
Edges format: one "u v w" per line.
"""
import argparse, collections, json, statistics, sys


def load_instance(path):
    with open(path) as f:
        d = json.load(f)
    n = d.get("ringers") or d.get("n")
    k = d.get("rounds") or d.get("k")
    cap = d.get("per_round") or d.get("cap")
    edges = [tuple(e) for e in d["quarrels"]]
    return n, k, cap, edges, d


def cmd_convert(args):
    n, k, cap, edges, _ = load_instance(args.instance)
    with open(args.out, "w") as f:
        for u, v, w in edges:
            f.write(f"{u} {v} {w}\n")
    print(f"wrote {len(edges)} edges to {args.out}")
    print(f"solver params: --n {n} --k {k} --cap {cap}")


def cmd_verify(args):
    if args.instance:
        n, k, cap, edges, _ = load_instance(args.instance)
    else:
        n, k, cap = args.n, args.k, args.cap
        edges = []
        with open(args.edges) as f:
            for line in f:
                if line.strip():
                    u, v, w = line.split()[:3]
                    edges.append((int(u), int(v), int(w)))
    with open(args.solution) as f:
        a = [int(x) for x in f.read().split()]
    ok = True
    if len(a) != n:
        print(f"INVALID: solution length {len(a)} != n {n}"); ok = False
    if a and (min(a) < 0 or max(a) >= k):
        print(f"INVALID: part id out of range [{min(a)},{max(a)}] vs k={k}"); ok = False
    sizes = collections.Counter(a)
    over = {t: s for t, s in sizes.items() if s > cap}
    if over:
        print(f"INVALID: parts over cap {cap}: {over}"); ok = False
    score = sum(w for u, v, w in edges if a[u] == a[v])
    print(f"score={score} sizes={sorted(sizes.values())} valid={ok}")
    if args.expect is not None and score != args.expect:
        print(f"MISMATCH: expected {args.expect}"); ok = False
    sys.exit(0 if ok else 1)


def cmd_stats(args):
    n, k, cap, edges, d = load_instance(args.instance)
    deg = [0] * n; wdeg = [0] * n
    for u, v, w in edges:
        deg[u] += 1; deg[v] += 1; wdeg[u] += w; wdeg[v] += w
    total_w = sum(w for _, _, w in edges)
    print(f"n={n} k={k} cap={cap} slack={k*cap-n} edges={len(edges)} "
          f"density={len(edges)/(n*(n-1)/2):.4f} total_weight={total_w}")
    print(f"weight dist: {dict(sorted(collections.Counter(w for _,_,w in edges).items()))}")
    for name, x in [("degree", deg), ("weighted_degree", wdeg)]:
        print(f"{name}: min={min(x)} max={max(x)} mean={statistics.mean(x):.1f} "
              f"sd={statistics.pstdev(x):.1f}")
    # expected score of a random balanced partition (sizes ~n/k)
    m = n // k
    print(f"random balanced partition expected score ~ "
          f"{total_w * k*m*(m-1) / (n*(n-1)):.0f}")
    for key in ("baseline", "keeper", "better", "family"):
        if key in d:
            print(f"{key}={d[key]}")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("convert"); p.add_argument("instance"); p.add_argument("out")
    p = sub.add_parser("verify")
    p.add_argument("solution"); p.add_argument("--instance")
    p.add_argument("--edges"); p.add_argument("--n", type=int)
    p.add_argument("--k", type=int); p.add_argument("--cap", type=int)
    p.add_argument("--expect", type=int)
    p = sub.add_parser("stats"); p.add_argument("instance")
    args = ap.parse_args()
    {"convert": cmd_convert, "verify": cmd_verify, "stats": cmd_stats}[args.cmd](args)
