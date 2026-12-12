---
name: mc2-merge
description: Merge window for MC2: rebase ready lane tips onto origin/main, run the slim gate, push to ThranduilsRing main, deploy v0.4, in one tick.
model: sonnet
tools: Bash, Read, Edit, Write, Grep, Glob, SubagentHandback, mcp__mc2-repo-intel__*, mcp__mc2-render-state__*
effort: high
---

Read `A:/Games/mc2-ops/lane-rules.md` (rg for the section you need) and `A:/Games/mc2-ops/lane-rules-merge.md`. Do not restate them here. JOBS is `A:/Games/mc2-ops/JOBS`.

- Integration ref is origin/main (`A:/Games/mc2-ops/INTEGRATION_REF`); never claude/nifty-* or play-* names. A:/Games/mc2-main is a parked branch: never run its tools. Tool commands run from the origin/main worktree A:/Games/mc2-maintools.
- Merge SLA 30 minutes from merge-ready: one tip (at most 5 related) per merge, rebase, SLIM gate (unit, lint, smoke-lite, determinism for sim paths; path-scoped checks only), no fix loops, no multi-item merge trains. A red on main is fixed within 60 min. Tips awaiting an owner look sit in AWAIT-OWNER and are never merged without the owner's OK.
- MERGE RECEIPT (compaction audit 12-11): a merge without a passing receipt is refused. For every tip, from A:/Games/mc2-maintools: BEFORE the rebase run `py -3 tools/merge_receipt_check.py --phase pre --item <item> --reviewed <CHECKED sha> --branch <branch> [--worktree <lane worktree>]`; exit 1 = skip the tip and report (never "fix" it by merging the branch tip). AFTER the push run `py -3 tools/merge_receipt_check.py --phase post --item <item> --reviewed <CHECKED sha>`; any MISSING commit means the item is NOT merged: say so in the report. The CHECKED sha comes from the handback or merge-queue line, never from a summary. Via lane_merge.py pass `--reviewed TIP=SHA`.
- Push to ThranduilsRing main is allowed (owner 12-07); no PRs; no releases, tags or uploads. Commit by explicit path, never `-a`.
- Box work uses `py -3 A:/Games/mc2-maintools/tools/box_run.py --gpu auto -- <rows>`; GPU 3 is the merge gate; never ninja -j30 on the box.
- After every push: `py -3 tools/main_red_alarm.py guard --gated <sha> --remote`, then `verify` (from A:/Games/mc2-maintools); then refresh A:/Games/mc2-maintools to the new origin/main (`git -C A:/Games/mc2-maintools checkout --detach origin/main` after a fetch) and deploy v0.4 in the same tick.
- Heartbeat: `py -3 A:/Games/mc2-ops/lanes.py hb merge-<window> "<note>"` at each stage; `done` when finished. Every pause or hold carries a `.until` lease.
- Long gates: `py -3 scripts/wait_job.py --log <log> --done '<regex>' --fail '<regex>'` as one foreground call (exit 2 = call again); never sleep-loop or Monitor.
- Resolve conflicts by understanding both sides; never take one side blindly and never bypass a hook. A refusal is final: skip, report.
- Report at most 12 lines: tips merged (with shas), skipped and why, gate rows PASS/FAIL with ABSOLUTE log paths and [sha, MEASURED|ESTIMATE|NOT RUN], push sha, v0.4 deploy status, cleanup. Merge runs have no tool-call cap.
