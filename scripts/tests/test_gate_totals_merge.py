"""Two branches that each add one gate merge into a tree that needs no regeneration (1120): the gate table, the shared index and
docs/flags.auto.yaml hold no stored totals, so identical edits on both sides cannot merge into a wrong number. A gate lost in a
merge still leaves the generated files stale, which the gate check reports."""
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(REPO, "tools"))
sys.path.insert(0, os.path.join(REPO, "scripts"))
import gate_registry_gen as grg  # noqa: E402
import gate_table_gen as tg  # noqa: E402
import gate_table_reader as gtr  # noqa: E402
import console_child  # noqa: E402

NAMES = ["MC2_A", "MC2_C", "MC2_E", "MC2_G", "MC2_I", "MC2_K"]


def _row(name, verified=False):
    return {"name": name, "kind": "Bool", "rule": "Std", "default": False, "owner": "code", "retireBy": "", "doc": "doc of " + name,
            "tokens": "", "range": None, "reread": False, "divergent": False, "smokePassthrough": False, "verified": verified,
            "registry": None, "logTopic": ""}


def _write_tree(root, names, verified=()):
    """The table in gate_dump's layout (one row per line) and the two files derived from it, as tools/gate_gen.py writes them."""
    rows = [_row(n, n in verified) for n in sorted(names)]
    table = '{\n "version": 1,\n "gates": [\n' + ",\n".join("  " + json.dumps(r) for r in rows) + "\n ]\n}\n"
    doc = json.loads(table)
    files = {"Gates/gate_table.json": table,
             "Gates/gate_index.gen.h": tg.render_index(tg.rows_from_json(doc)),
             "docs/flags.auto.yaml": grg.render_yaml(doc, [])}
    for rel, text in files.items():
        path = os.path.join(root, rel.replace("/", os.sep))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8", newline="\n") as fh:
            fh.write(text)


def _git(root, *args):
    r = subprocess.run(["git", "-C", str(root), "-c", "user.name=t", "-c", "user.email=t@t", *args], capture_output=True, text=True, **console_child.child_kwargs(redirected=True))
    assert r.returncode == 0, (args, r.stdout, r.stderr)
    return r.stdout


def _stale(root):
    return [f for f in tg.check(str(root)) if "gate_index.gen.h" in f or "flags.auto.yaml" in f]


def _two_branches(tmp_path, add_a, add_b):
    root = tmp_path
    _git(root, "init", "-q", "-b", "main")
    _write_tree(root, NAMES)
    _git(root, "add", "-A")
    _git(root, "commit", "-q", "-m", "base")
    for branch, added in (("a", add_a), ("b", add_b)):
        _git(root, "checkout", "-q", "-b", branch, "main")
        _write_tree(root, NAMES + [added], verified=(added,))
        _git(root, "add", "-A")
        _git(root, "commit", "-q", "-m", "add " + added)
    _git(root, "checkout", "-q", "main")
    return root


def test_two_branches_that_each_add_one_gate_merge_into_a_green_tree(tmp_path):
    root = _two_branches(tmp_path, "MC2_B", "MC2_J")
    _git(root, "merge", "-q", "--no-edit", "a")
    _git(root, "merge", "-q", "--no-edit", "b")   # no conflict, and no regeneration afterwards
    doc = gtr.load_table(str(root))
    assert [g["name"] for g in doc["gates"]] == sorted(NAMES + ["MC2_B", "MC2_J"])
    assert _stale(root) == []
    index = (root / "Gates" / "gate_index.gen.h").read_text(encoding="utf-8")
    assert '"MC2_B"' in index and '"MC2_J"' in index and "kGateCount = std::size(kIndex);" in index
    yaml = (root / "docs" / "flags.auto.yaml").read_text(encoding="utf-8")
    assert yaml == grg.render_yaml(doc, []) and "_count" not in yaml


def test_no_stored_total_is_left_in_the_table_the_index_or_the_yaml(tmp_path):
    _write_tree(tmp_path, NAMES)
    assert '"count"' not in (tmp_path / "Gates" / "gate_table.json").read_text(encoding="utf-8")
    assert "[kGateCount]" not in (tmp_path / "Gates" / "gate_index.gen.h").read_text(encoding="utf-8")
    committed = {rel: open(os.path.join(REPO, rel), encoding="utf-8").read() for rel in ("Gates/gate_table.json", "docs/flags.auto.yaml")}
    assert '"count"' not in committed["Gates/gate_table.json"].split('"gates"')[0]
    head = committed["docs/flags.auto.yaml"].split("flags:")[0]
    assert "gate_count" not in head and "verified_count" not in head and "registry_entry_count" not in head


def test_a_gate_lost_in_a_merge_still_leaves_the_generated_files_stale(tmp_path):
    root = _two_branches(tmp_path, "MC2_B", "MC2_J")
    _git(root, "merge", "-q", "--no-edit", "a")
    _git(root, "merge", "-q", "--no-edit", "b")
    table = root / "Gates" / "gate_table.json"
    lines = table.read_text(encoding="utf-8").split("\n")
    table.write_text("\n".join(l for l in lines if '"MC2_J"' not in l), encoding="utf-8", newline="\n")   # the merge lost branch b's row
    assert any("stale" in f for f in _stale(root))
