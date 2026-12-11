#!/usr/bin/env python3
"""Generate one-page lane-rules digests (tools-only, engine, merge) from lane-rules.md.

Tokens are cut by SELECTION, never by paraphrase: every kept line (bullet, table row, prose,
heading) is copied verbatim from lane-rules.md. A lane type drops whole lines (DROP below);
each section that lost lines gets one generated pointer line
"see <lane-rules.md> section N (<heading>)". Section headings are kept so "section N"
references in the rules resolve. A line not named in DROP is kept (new rules are in by default).

Each digest has a byte budget (BUDGET); an over-budget digest is still written but fails the
run / --check with a clear message. The footer carries the absolute rules path (lane slots
cannot resolve a relative one).

    py -3 tools/rules_digest.py                           # writes A:/Games/mc2-ops/digest-<type>.md
    py -3 tools/rules_digest.py --out-dir <dir> --check   # exit 1 if a file is stale or over budget
"""
import argparse
import re
import sys
from pathlib import Path

DEFAULT_RULES = Path("A:/Games/mc2-ops/lane-rules.md")  # drive-path: ok PC ops tool (orchestrator/lane prefix); never runs on the laptop gate
DEFAULT_OUT = Path("A:/Games/mc2-ops")  # drive-path: ok PC ops tool output dir
RULES_ABS = "A:/Games/mc2-ops/lane-rules.md"  # drive-path: ok PC ops rules path printed in the digest footer
FOOTER = f"full rules: {RULES_ABS}; read it only if a case is not covered"
TYPES = ("tools-only", "engine", "merge")
T, E, M = TYPES

# Byte budget per digest (UTF-8 bytes of the whole file).
# 12-11: section 1 (owner orders, carried whole) grew to ~7 KB in the 12-10 lane-rules rewrite, so the old 8.3-8.75 KB budgets were unreachable.
BUDGET = {T: 9600, E: 12000, M: 11900}

HEAD = {
    T: "Generated header (not a rule): tools-only lane (Python/scripts/docs/tests; no game runs, no deploy).",
    E: "Generated header (not a rule): engine lane (C++/shader/render/sim; PC does one final compile).",
    M: "Generated header (not a rule): merge/review runner (merge windows, gates, adversarial reviews; also read lane-rules-merge.md).",
}

# Lines a lane type does not carry, as (section_key, line-body prefix). The section key is the
# section number as a string or "owner"; the body is the line without a leading "- ".
# Each section that loses lines gets a pointer to it.
# lane-rules.md was restructured 12-10 (sections 3/5/6/10/11 and the old table rows are gone); DROP is now the lines each lane type does NOT carry,
# generated against that file (prefix = first 48 chars of the bullet body). Section 1 (owner orders) is always carried whole.
DROP = {
    'tools-only': [
        ('1', 'Not a top-down game'),
        ('1', 'Looks: a look change'),
        ('1', 'Toy equals game'),
        ('1', 'Features ship ON'),
        ('1', 'Temporal: NEVER'),
        ('2', "Briefs quote the owner's symptom verbatim and th"),
        ('3', 'No tool-call or time cap for any lane except Ble'),
        ('3', 'Checkpoint at 2x the plan estimate or 120 min, w'),
        ('3', 'Read cheaply: `rg -n` first, then Read with offs'),
        ('3', 'Waiting: ONE foreground call `py -3 scripts/wait'),
        ('3', 'Background waits: at most ONE watcher per thing,'),
        ('3', 'GPU discipline: hold a GPU lease only for the ru'),
        ('4', 'Games run BelowNormal; builds, cooks and tools I'),
        ('5', 'Worktree: PC slots A:/Games/mc2-slot01..07 via `'),
        ('5', "Warm trees only: the slot's warm build64-ninja t"),
        ('5', 'Install: G:/mc2-installs/<branch> unless the bri'),
        ('5', 'NEVER copy files into an install by hand: instal'),
        ('5', "Deliverables are not scratch: a lane's OUTPUT DA"),
        ('5', 'Disk: delete raw captures once the sheet exists;'),
        ('5', 'Owner exception (11-27): overnight or when the o'),
        ('6', 'PC: RTX 2070 SUPER plus RX 7900 XTX; lane games '),
        ('6', 'BOX (vast, 4x RTX 4060, live): GPU 3 is the merg'),
        ('6', 'BOX CLIENT: always `py -3 A:/Games/mc2-maintools'),
        ('6', 'Box has no pueue: never --queue/--status/--wait '),
        ('6', 'Box look proofs: a capture is the release look o'),
        ('6', 'PC load: Windows builds and pytest run on the bo'),
        ('7', 'Proof by change: docs `git diff --check`; toolin'),
        ('7', 'Look and render proofs use the section 1 views; '),
        ('7', 'Perf: offline proof (invariant or budget unit te'),
        ('7', '"Is X merged" for an owner-look fix is a CONTENT'),
        ('8', 'Codex (Sol/Astra) lanes delete nothing (its appr'),
        ('10', 'Plan gate: every lane except one-line owner twea'),
        ('10', 'Lane size: at most 3 items sharing one proof ses'),
        ('10', 'Ember (free first pass; `bash A:/Games/mc2-ops/e'),
        ('10', 'Reviews: Gemini via the agy bridge: `gemini-4-ne'),
        ('10', 'Overnight look lanes (owner away): a finished lo'),
        ('10', 'Merge SLA 30 minutes (owner 12-03): pushed withi'),
        ('10', 'Orchestrator before EVERY launch: `lane_slot.py '),
        ('11', 'BRIEF LINT (`tools/brief_lint.py`, called by bri'),
        ('11', 'LIVENESS: `py -3 tools/lane_liveness.py [--hours'),
        ('11', 'MAIN: after every push to main run `py -3 tools/'),
        ('11', '(owner 12-10) Plan reviews for anything bound to'),
        ('look-item', 'One open branch per look item. After 2 owner rej'),
        ('look-item', 'Queues have owners and time limits: the orchestr'),
    ],
    'engine': [
        ('2', "Briefs quote the owner's symptom verbatim and th"),
        ('3', 'No tool-call or time cap for any lane except Ble'),
        ('3', 'Checkpoint at 2x the plan estimate or 120 min, w'),
        ('3', 'Read cheaply: `rg -n` first, then Read with offs'),
        ('3', 'Waiting: ONE foreground call `py -3 scripts/wait'),
        ('3', 'Background waits: at most ONE watcher per thing,'),
        ('3', 'GPU discipline: hold a GPU lease only for the ru'),
        ('5', 'Worktree: PC slots A:/Games/mc2-slot01..07 via `'),
        ('5', "Warm trees only: the slot's warm build64-ninja t"),
        ('5', 'Install: G:/mc2-installs/<branch> unless the bri'),
        ('5', 'NEVER copy files into an install by hand: instal'),
        ('5', "Deliverables are not scratch: a lane's OUTPUT DA"),
        ('5', 'Disk: delete raw captures once the sheet exists;'),
        ('5', 'Owner exception (11-27): overnight or when the o'),
        ('6', 'PC: RTX 2070 SUPER plus RX 7900 XTX; lane games '),
        ('6', 'BOX (vast, 4x RTX 4060, live): GPU 3 is the merg'),
        ('6', 'BOX CLIENT: always `py -3 A:/Games/mc2-maintools'),
        ('6', 'Box has no pueue: never --queue/--status/--wait '),
        ('6', 'Box look proofs: a capture is the release look o'),
        ('6', 'PC load: Windows builds and pytest run on the bo'),
        ('7', 'Proof by change: docs `git diff --check`; toolin'),
        ('7', 'Look and render proofs use the section 1 views; '),
        ('7', '"Is X merged" for an owner-look fix is a CONTENT'),
        ('8', 'Codex (Sol/Astra) lanes delete nothing (its appr'),
        ('10', 'Plan gate: every lane except one-line owner twea'),
        ('10', 'Lane size: at most 3 items sharing one proof ses'),
        ('10', 'Ember (free first pass; `bash A:/Games/mc2-ops/e'),
        ('10', 'Reviews: Gemini via the agy bridge: `gemini-4-ne'),
        ('10', 'Overnight look lanes (owner away): a finished lo'),
        ('10', 'Merge SLA 30 minutes (owner 12-03): pushed withi'),
        ('10', 'Orchestrator before EVERY launch: `lane_slot.py '),
        ('11', 'BRIEF LINT (`tools/brief_lint.py`, called by bri'),
        ('11', 'LIVENESS: `py -3 tools/lane_liveness.py [--hours'),
        ('11', 'MAIN: after every push to main run `py -3 tools/'),
        ('11', '(owner 12-10) Plan reviews for anything bound to'),
        ('look-item', 'One open branch per look item. After 2 owner rej'),
        ('look-item', 'Queues have owners and time limits: the orchestr'),
    ],
    'merge': [
        ('2', 'Size ceiling: non-runtime lines (tests, tools, d'),
        ('2', "The brief's MINIMUM HAND-BACK line (else every D"),
        ('2', "Briefs quote the owner's symptom verbatim and th"),
        ('3', 'No tool-call or time cap for any lane except Ble'),
        ('3', 'Checkpoint at 2x the plan estimate or 120 min, w'),
        ('3', 'Read cheaply: `rg -n` first, then Read with offs'),
        ('3', 'Waiting: ONE foreground call `py -3 scripts/wait'),
        ('3', 'Background waits: at most ONE watcher per thing,'),
        ('3', 'GPU discipline: hold a GPU lease only for the ru'),
        ('4', 'Games run BelowNormal; builds, cooks and tools I'),
        ('5', 'Worktree: PC slots A:/Games/mc2-slot01..07 via `'),
        ('5', "Warm trees only: the slot's warm build64-ninja t"),
        ('5', 'Install: G:/mc2-installs/<branch> unless the bri'),
        ('5', 'NEVER copy files into an install by hand: instal'),
        ('5', "Deliverables are not scratch: a lane's OUTPUT DA"),
        ('5', 'Disk: delete raw captures once the sheet exists;'),
        ('5', 'Owner exception (11-27): overnight or when the o'),
        ('6', 'PC: RTX 2070 SUPER plus RX 7900 XTX; lane games '),
        ('6', 'BOX (vast, 4x RTX 4060, live): GPU 3 is the merg'),
        ('6', 'BOX CLIENT: always `py -3 A:/Games/mc2-maintools'),
        ('6', 'Box has no pueue: never --queue/--status/--wait '),
        ('6', 'Box look proofs: a capture is the release look o'),
        ('6', 'PC load: Windows builds and pytest run on the bo'),
        ('7', 'Proof by change: docs `git diff --check`; toolin'),
        ('7', 'Look and render proofs use the section 1 views; '),
        ('7', 'Perf: offline proof (invariant or budget unit te'),
        ('7', '"Is X merged" for an owner-look fix is a CONTENT'),
        ('8', 'Codex (Sol/Astra) lanes delete nothing (its appr'),
        ('10', 'Plan gate: every lane except one-line owner twea'),
        ('10', 'Lane size: at most 3 items sharing one proof ses'),
        ('10', 'Ember (free first pass; `bash A:/Games/mc2-ops/e'),
        ('10', 'Reviews: Gemini via the agy bridge: `gemini-4-ne'),
        ('10', 'Overnight look lanes (owner away): a finished lo'),
        ('10', 'Orchestrator before EVERY launch: `lane_slot.py '),
        ('11', 'BRIEF LINT (`tools/brief_lint.py`, called by bri'),
        ('11', 'LIVENESS: `py -3 tools/lane_liveness.py [--hours'),
        ('11', '(owner 12-10) Plan reviews for anything bound to'),
        ('look-item', 'One open branch per look item. After 2 owner rej'),
        ('look-item', 'Queues have owners and time limits: the orchestr'),
    ],
}


def _body(line):
    return line[2:] if line.startswith("- ") else line


def parse(text):
    """Return (preamble, items): preamble = prose lines between the title and the first section
    heading; items = [(section_key, heading_line, line)] for every non-blank line of a section
    (bullets, table rows and prose), in file order."""
    pre, items, sec, head, seen_title = [], [], None, None, False
    for raw in text.splitlines():
        line = raw.rstrip()
        if not line.strip():
            continue
        if line.startswith("## "):
            m = re.match(r"^## (\d+)\.", line)
            sec = m.group(1) if m else ("owner" if line.startswith("## Owner rules") else line[3:].split()[0].lower())
            head = line
            continue
        if line.startswith("# ") and not seen_title:
            seen_title = True
            continue
        if sec is None:
            pre.append(line)
        else:
            items.append((sec, head, line))
    return pre, items


def dropped(sec, line, typ):
    b = _body(line)
    return any(sec == s and b.startswith(p) for s, p in DROP[typ])


def pointer(sec, head):
    title = re.sub(r"\s*\(.*$", "", re.sub(r"^## (\d+\.\s*)?", "", head)).strip()
    where = f"section {sec}" if sec.isdigit() else "its Owner rules section"
    return f"see {RULES_ABS} {where} ({title})"


def render(pre, items, typ):
    out = ["# MC2 lane rules digest: " + typ, HEAD[typ]]
    out += pre
    order, by_sec, heads = [], {}, {}
    for sec, head, line in items:
        if sec not in by_sec:
            order.append(sec)
            by_sec[sec], heads[sec] = [], head
        by_sec[sec].append((line, dropped(sec, line, typ)))
    for sec in order:
        kept = [l for l, d in by_sec[sec] if not d]
        out.append("")
        if kept:
            out.append(heads[sec])
        prev_table = False
        for l in kept:
            tab = l.startswith("|")
            if tab != prev_table:
                out.append("")
            out.append(l)
            prev_table = tab
        if any(d for _l, d in by_sec[sec]):
            if prev_table:
                out.append("")
            out.append(pointer(sec, heads[sec]))
    out += ["", FOOTER]
    text = "\n".join(out) + "\n"
    while "\n\n\n" in text:
        text = text.replace("\n\n\n", "\n\n")
    return text


def generate(rules_path=DEFAULT_RULES):
    pre, items = parse(Path(rules_path).read_text(encoding="utf-8"))
    return {t: render(pre, items, t) for t in TYPES}


def over_budget(digests):
    return [f"OVER BUDGET: digest-{t}.md is {len(b.encode('utf-8'))} bytes (budget {BUDGET[t]}); add lines to DROP[{t!r}] in tools/rules_digest.py"
            for t, b in digests.items() if len(b.encode("utf-8")) > BUDGET[t]]


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--rules", default=str(DEFAULT_RULES))
    ap.add_argument("--out-dir", default=str(DEFAULT_OUT))
    ap.add_argument("--check", action="store_true", help="exit 1 if a digest on disk differs from the generated one or is over budget")
    args = ap.parse_args(argv)
    digests = generate(args.rules)
    bad = 0
    for typ, body in digests.items():
        path = Path(args.out_dir) / f"digest-{typ}.md"
        if args.check:
            if not path.exists() or path.read_text(encoding="utf-8") != body:
                print(f"STALE {path}")
                bad += 1
            continue
        path.write_text(body, encoding="utf-8", newline="\n")
        print(f"{path}: {len(body.encode('utf-8'))} bytes (budget {BUDGET[typ]})")
    for msg in over_budget(digests):
        print(msg)
        bad += 1
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
