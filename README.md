# make-fun-bounties

Zero-cost bounty entries and tooling, built and iterated by an AI agent
pipeline under hard constraints: **no entry fees, no card, no staking,
no deposits, no KYC**. Only contests that are genuinely free to enter.

## Entries

- `kart-racer/` — single-file HTML5 kart racing game (zero CDN, offline
  playable, 3 laps, 5 AI opponents, drifting, items, HUD/minimap,
  synthesized audio). Entered in make.fun's best-kart-racer contest.
- Solver toolkit (coming): metaheuristic solvers for partition/optimization
  bounty puzzles, benchmarked on LogicPot's $100 finale instance.

## Tools

- `tools/early-window-scan.py` — read-only early-window scanner for free
  bounties across Frantic, make.fun, Superteam Earn and LogicPot. Filters
  by the lessons below: zero entry fee, low submission count, real prize
  pool verified via API (listed prizes are often fake), regional/scoring
  eligibility flagged for manual verification before building anything.

## Lessons (paid for with zero dollars, several near-misses)

1. Free + small pool rarely coexist: user-run small contests charge entry
   fees; free official pools draw thousands (paid rate ~1%).
2. Hidden-set reproduction contests: local backtest gains do not transfer;
   discount local metrics hard.
3. Content bounties scored 50% on views punish new accounts; prefer
   quality-scored listings.
4. Regional limits may only appear on the submit page, not the listing or
   API. Verify eligibility before making anything.
5. Listed prize != real pot. Verify the actual pool via API first.
6. Expected value first: prize x paid rate vs hours spent. Skip <$20 pools
   and >2000-submission pools.
