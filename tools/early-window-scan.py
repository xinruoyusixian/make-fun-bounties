#!/usr/bin/env python3
"""Early-window scan for free bounties (Frantic + make.fun + Superteam + LogicPot).

2026-12-26 upgrade (xu: stop repeating, iterate): added Superteam new-listing
monitor (public /api/listings; region limits are NOT in the API, so hits are
flagged "verify submit page region first" per 2026-12-25 AI-in-Action lesson)
and LogicPot real-pot monitor (/api/status pot_usdc >= $10; listed prize is
often fake, actual pot is the only signal).

Built 2026-12-24 from lessons-learned.md: the daily 10:41 check cannot catch
Frantic first-come tasks or make.fun races in their first hours (open world
game opened in the morning and already had 3,101 submissions by 11:00).
This script only reads two public APIs, filters by the agreed criteria, and
prints JSON hits that were not seen before. No credentials, no writes except
its own seen-state file. A cron agent runs it and stays silent on no hits.

Criteria (zero-cost hard constraints + 2026-12-24 lessons):
- Frantic: open bounty, price >= $2, claim slots available.
- make.fun: entryFeeUsd is null, submissions < 500, reward >= $20,
  paidPlaces >= 5, deadline > 12h away, published within 48h.
  Excluded by keyword: Sharpe/Rego desk (hidden-set, two REJECTED),
  Boost / bring-most / get-most (promotion, zero-follower disadvantage),
  predicted (needs a week of bot trading on a third party).
"""
import json
import os
import sys
import urllib.request
from datetime import datetime, timedelta, timezone

STATE = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                     "early-window-seen.json")
UA = {"User-Agent": "Mozilla/5.0 (compatible; bounty-early-window/1.0)"}
EXCLUDE = ("sharpe", "rego", "boost", "bring most", "get most", "predicted")


def fetch(url):
    # urllib hits http.client.IncompleteRead through this environment's
    # proxy (2026-12-24, both APIs); curl reads the same endpoints fine.
    import subprocess
    last = None
    for _ in range(3):
        try:
            out = subprocess.run(
                ["curl", "-s", "--max-time", "20", "-A", UA["User-Agent"], url],
                capture_output=True, text=True, timeout=30, check=True)
            return json.loads(out.stdout)
        except Exception as e:  # noqa: BLE001 - retry any transient failure
            last = e
    raise last


def frantic_hits(board):
    hits = []
    for b in board.get("board", {}).get("open_bounties", []):
        slots = b.get("claim_slots", {})
        if (b.get("price_usd") or 0) >= 2 and (slots.get("available") or 0) > 0:
            hits.append({
                "source": "frantic",
                "id": str(b.get("number") or b.get("url")),
                "title": b.get("title"),
                "price_usd": b.get("price_usd"),
                "slots_available": slots.get("available"),
                "url": "https://gofrantic.com" + (b.get("url") or ""),
            })
    return hits


def makefun_hits(data, now):
    hits = []
    for it in data.get("items", []):
        title = (it.get("title") or "")
        if any(k in title.lower() for k in EXCLUDE):
            continue
        if it.get("entryFeeUsd") is not None:
            continue
        if (it.get("submissionCount") or 0) >= 500:
            continue
        if (it.get("rewardAmount") or 0) < 20:
            continue
        if (it.get("paidPlaces") or 0) < 5:
            continue
        try:
            deadline = datetime.fromisoformat(
                it["deadline"].replace("Z", "+00:00"))
            published = datetime.fromisoformat(
                it["publishedAt"].replace("Z", "+00:00"))
        except (KeyError, ValueError, AttributeError):
            continue
        if deadline - now < timedelta(hours=12):
            continue
        if now - published > timedelta(hours=48):
            continue
        hits.append({
            "source": "make.fun",
            "id": it.get("id"),
            "title": title,
            "reward_usd": it.get("rewardAmount"),
            "paid_places": it.get("paidPlaces"),
            "submissions": it.get("submissionCount"),
            "deadline": it.get("deadline"),
            "url": "https://make.fun" + (it.get("url") or ""),
        })
    return hits


ST_EXCLUDE_SLUGS = {  # already evaluated / regional / needs real trading
    "multihopper-build-and-route-challenge-up-to-dollar50000-revenue-share-1",
    "ai-in-action-share-your-workflows-strategies-and-setups",
    "create-and-earn-with-transit-share-your-trading-experience",
    "tokenpocket-holiday-creator-challenge",
    "superteam-uk-internships-with-startups",
    "build-station-winter-challenge-race-updates",  # needs real workshop attendance
}
ST_REGION_HINTS = ("meteoramy", "ukraine", "malaysia", "internship")


def superteam_hits(data, now):
    hits = []
    for it in data if isinstance(data, list) else []:
        if it.get("status") != "OPEN" or it.get("type") != "bounty":
            continue
        slug = it.get("slug") or ""
        if slug in ST_EXCLUDE_SLUGS:
            continue
        if any(k in (it.get("title") or "").lower() for k in ST_REGION_HINTS):
            continue
        subs = (it.get("_count") or {}).get("Submission") or 0
        if subs >= 500 or (it.get("rewardAmount") or 0) < 200:
            continue
        try:
            deadline = datetime.fromisoformat(
                it["deadline"].replace("Z", "+00:00"))
        except (KeyError, ValueError, AttributeError):
            continue
        if deadline - now < timedelta(hours=48):
            continue
        hits.append({
            "source": "superteam", "id": slug, "title": it.get("title"),
            "reward": it.get("rewardAmount"), "token": it.get("token"),
            "submissions": subs, "deadline": it.get("deadline"),
            "url": "https://superteam.fun/earn/listing/" + slug,
            "note": "API has no region field: open submit page and verify "
                    "REGIONAL eligibility + scoring (views %?) BEFORE making",
        })
    return hits


def logicpot_hits(data, now):
    p = (data or {}).get("puzzle") or {}
    try:
        pot = float(p.get("pot_usdc") or 0)
    except (TypeError, ValueError):
        return []
    if p.get("status") != "open" or pot < 10:
        return []
    return [{"source": "logicpot", "id": p.get("id"),
             "title": "LogicPot daily puzzle, real pot $" + str(pot),
             "pot_usdc": pot, "closes_at": p.get("closes_at"),
             "url": "https://logicpot.com",
             "note": "pot verified via /api/status; use free attempts only, "
                     "solver toolkit in hidden_files/solver-toolkit/"}]


def main():
    now = datetime.now(timezone.utc)
    if "--fixture" in sys.argv:  # offline logic test, no network
        frantic = {"board": {"open_bounties": [
            {"number": 999, "title": "Write a guide", "price_usd": 5,
             "claim_slots": {"available": 3}, "url": "/bounties/999"},
            {"number": 998, "title": "Too cheap", "price_usd": 1,
             "claim_slots": {"available": 3}, "url": "/bounties/998"}]}}
        makefun = {"items": [
            {"id": "a", "title": "Best tiny game", "entryFeeUsd": None,
             "submissionCount": 40, "rewardAmount": 100, "paidPlaces": 10,
             "deadline": (now + timedelta(days=3)).isoformat(),
             "publishedAt": (now - timedelta(hours=1)).isoformat(),
             "url": "/bounty/a"},
            {"id": "b", "title": "Sharpe desk new round", "entryFeeUsd": None,
             "submissionCount": 10, "rewardAmount": 250, "paidPlaces": 50,
             "deadline": (now + timedelta(days=7)).isoformat(),
             "publishedAt": now.isoformat(), "url": "/bounty/b"},
            {"id": "c", "title": "Paid small race", "entryFeeUsd": "1.00",
             "submissionCount": 5, "rewardAmount": 50, "paidPlaces": 5,
             "deadline": (now + timedelta(days=3)).isoformat(),
             "publishedAt": now.isoformat(), "url": "/bounty/c"}]}
        st = [{"status": "OPEN", "type": "bounty", "slug": "new-global-thing",
               "title": "Write about X", "rewardAmount": 500, "token": "USDC",
               "_count": {"Submission": 12},
               "deadline": (now + timedelta(days=7)).isoformat()},
              {"status": "OPEN", "type": "bounty",
               "slug": "ai-in-action-share-your-workflows-strategies-and-setups",
               "title": "AI in Action", "rewardAmount": 750, "token": "USDG",
               "_count": {"Submission": 11},
               "deadline": (now + timedelta(days=7)).isoformat()}]
        lp = {"puzzle": {"id": "2026-12-27", "status": "open",
                         "pot_usdc": "25.00", "closes_at": "x"}}
        lp0 = {"puzzle": {"id": "2026-12-26", "status": "open",
                          "pot_usdc": "0.00"}}
        hits = (frantic_hits(frantic) + makefun_hits(makefun, now)
                + superteam_hits(st, now) + logicpot_hits(lp, now)
                + logicpot_hits(lp0, now))
        assert [h["id"] for h in hits] == ["999", "a", "new-global-thing",
                                           "2026-12-27"], hits
        print(json.dumps({"fixture_ok": True, "hits": hits},
                         ensure_ascii=False))
        return

    seen = set()
    if os.path.exists(STATE):
        with open(STATE) as f:
            seen = set(json.load(f))
    hits, errors = [], []
    for name, url, fn in (
            ("frantic", "https://gofrantic.com/v1/board", frantic_hits),
            ("make.fun", "https://make.fun/api/competitions?status=open",
             lambda d: makefun_hits(d, now)),
            ("superteam", "https://superteam.fun/api/listings?take=50",
             lambda d: superteam_hits(d, now)),
            ("logicpot", "https://logicpot.com/api/status",
             lambda d: logicpot_hits(d, now))):
        try:
            hits += fn(fetch(url))
        except Exception as e:  # one source down must not kill the scan
            errors.append(f"{name}: {type(e).__name__}")
    new = [h for h in hits if f"{h['source']}:{h['id']}" not in seen]
    seen |= {f"{h['source']}:{h['id']}" for h in hits}
    with open(STATE, "w") as f:
        json.dump(sorted(seen), f)
    print(json.dumps({"new_hits": new, "errors": errors},
                     ensure_ascii=False))


if __name__ == "__main__":
    main()
