"""SSD-WEAR-1215 ratchet: no new full-install copy/clone call sites in the merge/gate/smoke tooling without review.

Each make-isolated-deploy / copytree call writes gigabytes (an install snapshot is ~8.8 GB of real copies: paks are never hardlinked).
On 12-15 one clone per sim row (532 GB) and an unread seed snapshot (~150 GB) wore the G: SSD. Every call site below is pinned with
why it is bounded; adding one fails this test until it is reviewed and listed here. Rule (mc2-merge.md, lane-rules.md): never copy or
clone installs or build dirs per row; reuse the window install and the slot build.
"""
import os
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "scripts"))

#: file -> number of code lines that start an install copy (make-isolated-deploy invocation or shutil.copytree), each one bounded:
PINNED = {
    "tools/pc_run.py": 2,          # one shared sim clone per run (clone_install_for); bootstrap of a NEW lane install from the lean seed
    "scripts/merge_gate.py": 4,    # lane rehearsal install bootstrap; fresh --install bootstrap (only without a manifest); published dir swap; mods into a fresh install
    "scripts/gate_reuse.py": 1,    # deployed-seed snapshot, opt-in only (MC2_GATE_SEED_SNAPSHOT=1)
    "scripts/run_smoke.py": 0,
    "tools/visual_verify/ab.py": 2,  # shaders/ dir swaps only (MBs), the stage itself is the reviewed stage_install
}
CALL = re.compile(r"(make-isolated-deploy\.py['\"]\s*[,)]|make-isolated-deploy\.py\"\)|shutil\.copytree\()")


def copy_sites(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        lines = f.read().splitlines()
    out = []
    for i, ln in enumerate(lines, 1):
        code = ln.split("#", 1)[0]
        if "print(" in code or code.strip().startswith(('"""', "'")):
            continue
        if CALL.search(code):
            out.append(f"{rel}:{i}: {ln.strip()[:120]}")
    return out


def test_no_new_install_copy_call_sites():
    found = {rel: copy_sites(rel) for rel in PINNED}
    grown = {rel: sites for rel, sites in found.items() if len(sites) > PINNED[rel]}
    assert not grown, ("new install copy/clone call site(s): never copy or clone an install or build dir per row or per window; reuse "
                       "the window install and slot build (SSD-WEAR-1215). If it is bounded, pin it in PINNED with why:\n"
                       + "\n".join(s for v in grown.values() for s in v))


def test_merge_sim_rows_make_exactly_one_install_copy(tmp_path, monkeypatch):
    """The real clone helper over three sim rows: ONE make-isolated-deploy, every row pointed at the same clone."""
    import pc_run
    c = pc_run.Ctx(tmp_path / "repo", tmp_path / "inst", tmp_path / "out", 4)
    sim, _ = pc_run.sim_row_split([pc_run.plan(r, c) for r in ("smoke-lite", "determinism:mc2_10", "determinism:mc2_01", "saveload:mc2_16")])
    copies = []
    monkeypatch.setattr(pc_run, "run_cmd", lambda cmd, *a, **k: copies.append(cmd) if "make-isolated-deploy" in " ".join(map(str, cmd)) else 0)
    made = pc_run.clone_install_for(sim, c, None)
    assert len(copies) == 1 and len(sim) == 3
    assert {str(made) in " ".join(map(str, s.cmds[0]["argv"])) for s in sim} == {True}


def test_seed_snapshot_stays_opt_in(monkeypatch):
    import gate_reuse
    monkeypatch.delenv(gate_reuse.SEED_SNAPSHOT_ENV, raising=False)
    monkeypatch.setattr(gate_reuse, "install_current", lambda *a: (_ for _ in ()).throw(AssertionError("snapshot path ran")))
    gate_reuse.save_deployed("x", ROOT, "h")   # returns before any check or copy
