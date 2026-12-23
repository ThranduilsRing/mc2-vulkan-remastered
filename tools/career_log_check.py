#!/usr/bin/env python3
"""career_log_check - check the [CAREER v1] witness lines of a career proof run.

WHAT: reads a game log (a stdout/stderr capture or mc2.log), keeps the `[CAREER v1] event=...` lines and checks the contract loop
(GAMEPLAY-18.5/18.6, career B): one `start`, then per contract `launch` -> `roster kept=1` -> `debrief` -> `settle`, contract ids rising
by one, every settle mirroring the ledger (`funds` == `cbills`, `cbills` == `cbills_before` + `delta`: one money source, nothing paid
twice; the debrief row logs the ledger BEFORE the campaign's own completion pay, so the ledger may legitimately move between debrief and settle), and no `roster_changed` / `settle_refused` / `debrief_refused` / `launch_refused` line. `qualify` lines may appear anywhere.
`travel` (GAMEPLAY-18.10) and `hire` (GAMEPLAY-18.13) lines may sit between contracts: `cbills` == `cbills_before` - `cost` and
`funds` == `cbills`.
WHY: the career B proofs (briefs 311-314) read these lines instead of eyeballing a log.

  py -3 tools/career_log_check.py LOG [--contracts N] [--allow-refused]

Prints one JSON summary line. Exit 0: the loop holds and at least N contracts settled (default 1); 1: a violation (listed);
2: the log is unreadable or holds no career line.
"""
from __future__ import annotations

import argparse
import json
import re
import sys

LINE = re.compile(r"\[CAREER v1\] event=(\w+)(.*)$")
FIELD = re.compile(r'(\w+)=("[^"]*"|\S+)')
ERRORS = ("roster_changed", "settle_refused", "debrief_refused", "travel_refused", "mirror_refused")
FEES = {"travel": "GAMEPLAY-18.10", "hire": "GAMEPLAY-18.13"}   # between-contract C-bill spends: cbills = cbills_before - cost


def parse(text: str) -> list[tuple[str, dict[str, str]]]:
    out = []
    for raw in text.splitlines():
        m = LINE.search(raw)
        if m:
            out.append((m.group(1), {k: v.strip('"') for k, v in FIELD.findall(m.group(2))}))
    return out


def _int(fields: dict[str, str], key: str) -> int | None:
    try:
        return int(fields[key])
    except (KeyError, ValueError):
        return None


def check(events: list[tuple[str, dict[str, str]]], contracts: int = 1, allow_refused: bool = False) -> tuple[list[str], dict]:
    problems: list[str] = []
    state = "none"          # none -> started -> launched -> rostered -> debriefed -> settled -> launched ...
    contract = 0
    settled = 0
    mission = ""
    mission_key = ""        # with the mod: packs share mission names
    won_missions: set[str] = set()
    for i, (event, f) in enumerate(events, 1):
        where = f"line {i} event={event}"
        if event == "qualify":
            continue
        if event in ERRORS:
            problems.append(f"{where}: error event")
            continue
        if event == "launch_refused":
            if not allow_refused:
                problems.append(f"{where}: launch refused ({f.get('reason', '?')})")
            continue
        if event == "start":
            if state != "none":
                problems.append(f"{where}: a second start")
            state = "started"
        elif event == "launch":
            if state not in ("started", "settled"):
                problems.append(f"{where}: launch while {state}")
            cid = _int(f, "contract")
            if cid != contract + 1:
                problems.append(f"{where}: contract {cid}, expected {contract + 1}")
            contract = cid if cid is not None else contract + 1
            mission = f.get("mission", "").lower()
            mission_key = f.get("mod", "-").lower() + "/" + mission
            if mission and mission_key in won_missions:   # GAMEPLAY-18.12: a won mission is never offered again (either order)
                problems.append(f"{where}: {mission} was already won")
            state = "launched"
        elif event == "roster":
            if state != "launched":
                problems.append(f"{where}: roster line while {state}")
            if f.get("kept") != "1":
                problems.append(f"{where}: the launch did not keep the roster")
            state = "rostered"
        elif event == "debrief":
            if state != "rostered":
                problems.append(f"{where}: debrief while {state}")
            if _int(f, "contract") != contract:
                problems.append(f"{where}: debrief of contract {f.get('contract')}, expected {contract}")
            state = "debriefed"
        elif event == "settle":
            if state != "debriefed":
                problems.append(f"{where}: settle while {state}")
            if _int(f, "contract") != contract:
                problems.append(f"{where}: settle of contract {f.get('contract')}, expected {contract}")
            funds, cbills, before, delta = (_int(f, k) for k in ("funds", "cbills", "cbills_before", "delta"))
            if funds is None or funds != cbills:
                problems.append(f"{where}: career funds {funds} do not mirror the ledger {cbills}")
            if None in (cbills, before, delta) or cbills != before + delta:
                problems.append(f"{where}: ledger {before} + delta {delta} != {cbills} (paid twice or not at all)")
            settled += 1
            if f.get("won") == "1" and mission:
                won_missions.add(mission_key)
            state = "settled"
        elif event in FEES:   # between contracts only; the fee leaves the ledger once and funds mirror it
            if state not in ("started", "settled"):
                problems.append(f"{where}: {event} while {state}")
            funds, cbills, before, cost = (_int(f, k) for k in ("funds", "cbills", "cbills_before", "cost"))
            if funds is None or funds != cbills:
                problems.append(f"{where}: career funds {funds} do not mirror the ledger {cbills}")
            if None in (cbills, before, cost) or cost < 0 or cbills != before - cost:
                problems.append(f"{where}: ledger {before} - cost {cost} != {cbills} (fee charged twice or not at all)")
        elif event == "sale":   # GAMEPLAY-18.15: between contracts only; the price enters the ledger once and funds mirror it
            if state not in ("started", "settled"):
                problems.append(f"{where}: sale while {state}")
            funds, cbills, before, price = (_int(f, k) for k in ("funds", "cbills", "cbills_before", "price"))
            if funds is None or funds != cbills:
                problems.append(f"{where}: career funds {funds} do not mirror the ledger {cbills}")
            if None in (cbills, before, price) or price < 0 or cbills != before + price:
                problems.append(f"{where}: ledger {before} + price {price} != {cbills} (paid twice or not at all)")
    if state == "none":
        problems.append("no start line")
    if settled < contracts:
        problems.append(f"{settled} contract(s) settled, expected at least {contracts}")
    return problems, {"events": len(events), "contracts": contract, "settled": settled, "state": state}


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("log")
    ap.add_argument("--contracts", type=int, default=1, help="contracts that must have settled (default 1)")
    ap.add_argument("--allow-refused", action="store_true", help="a launch_refused line is not a violation")
    args = ap.parse_args(argv)
    try:
        with open(args.log, encoding="utf-8", errors="replace") as fh:
            events = parse(fh.read())
    except OSError as e:
        print(json.dumps({"ok": False, "error": str(e)}))
        return 2
    if not events:
        print(json.dumps({"ok": False, "error": "no [CAREER v1] line"}))
        return 2
    problems, summary = check(events, args.contracts, args.allow_refused)
    print(json.dumps({"ok": not problems, **summary, "problems": problems}))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
