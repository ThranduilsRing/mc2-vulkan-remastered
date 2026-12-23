"""tools/gate_table_gen.py and tools/gate_registry_gen.py: index rendering, the derived registry rows and yaml,
and the stage-A checks; scripts/gate_table_reader.py: the JSON reader the Python tools share."""
import json
from pathlib import Path
import os
import sys

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(REPO, "tools"))
sys.path.insert(0, os.path.join(REPO, "scripts"))
import gate_registry_gen as grg  # noqa: E402
import gate_table_gen as tg  # noqa: E402
import gate_table_reader as gtr  # noqa: E402


def gate(name, kind="Bool", rule="Std", default=False, registry=None, **kw):
    g = {"name": name, "kind": kind, "rule": rule, "default": default, "owner": "code", "retireBy": "",
         "doc": "doc of " + name, "tokens": "", "range": None, "reread": False, "divergent": False,
         "smokePassthrough": False, "verified": False, "registry": registry, "logTopic": ""}
    g.update(kw)
    return g


def doc_of(*gates):
    return {"version": 1, "gates": sorted(gates, key=lambda g: g["name"])}


def test_cpp_string_escapes_quotes_backslashes_and_non_ascii():
    assert tg.cpp_str('a"b\\c') == '"a\\"b\\\\c"'
    assert tg.cpp_str("é") == '"\\u00e9"'


def test_index_lists_every_row_with_kind_rule_and_tokens():
    rs = tg.rows_from_json(doc_of(gate("MC2_A", kind="Enum", tokens="x|y"), gate("MC2_B")))
    text = tg.render_index(rs)
    assert "kGateCount = std::size(kIndex);" in text and "[kGateCount]" not in text and "= 2;" not in text
    assert '{"MC2_A", Kind::Enum, Rule::Std, "x|y"},' in text
    assert '{"MC2_B", Kind::Bool, Rule::Std, {}},' in text
    assert text.index('"MC2_A"') < text.index('"MC2_B"')


def _tree(tmp_path, stale_index=False):
    doc = doc_of(gate("MC2_A"), gate("MC2_B"))
    gdir = tmp_path / "Gates"
    gdir.mkdir()
    (gdir / "gate_table.json").write_text(json.dumps(doc), encoding="utf-8")
    text = tg.render_index(tg.rows_from_json(doc))
    if stale_index:
        text = text.replace("MC2_A", "MC2_AA")
    (gdir / "gate_index.gen.h").write_text(text, encoding="utf-8", newline="\n")
    return str(tmp_path)


def test_check_accepts_a_matching_index(tmp_path):
    fails = tg.check(_tree(tmp_path))
    assert [f for f in fails if "stale" in f and "index" in f or "sorted" in f] == []


def test_check_flags_a_stale_index(tmp_path):
    assert any("gate_index.gen.h is stale" in f for f in tg.check(_tree(tmp_path, stale_index=True)))


def _own_tree(tmp_path, *new):
    """A tree whose shared index lists MC2_A and MC2_B and whose table also has the `new` gates."""
    root = _tree(tmp_path)
    doc = doc_of(gate("MC2_A"), gate("MC2_B"), *new)
    (tmp_path / "Gates" / "gate_table.json").write_text(json.dumps(doc), encoding="utf-8")
    (tmp_path / "code").mkdir()
    return root


def test_a_new_gate_gets_its_own_header_and_leaves_the_shared_index_alone(tmp_path, monkeypatch):
    monkeypatch.setattr(grg, "write_all", lambda root, doc: [])
    monkeypatch.setattr(grg, "check_all", lambda root, doc: [])
    root = _own_tree(tmp_path, gate("MC2_AB", kind="Enum", tokens="x|y", default="x", verified=True))
    index = tmp_path / "Gates" / "gate_index.gen.h"
    before, stamp = index.read_bytes(), index.stat().st_mtime_ns
    reader = tmp_path / "code" / "r.h"
    reader.write_bytes(b'#ifndef R_H\r\n#define R_H\r\n#include "x.h"\r\n#if W\r\n#include "w.h"\r\n#endif\r\n'
                       b'int f() { return gate::is<"MC2_AB", "y">(); }\r\n#endif\r\n')
    tg.give_new_rows_own_headers(root)
    assert tg.write_index(root) == 0
    assert (index.read_bytes(), index.stat().st_mtime_ns) == (before, stamp)
    own = (tmp_path / "Gates" / "own" / "MC2_AB.h").read_text(encoding="utf-8")
    assert 'kOwn<"MC2_AB"> = {"MC2_AB", Kind::Enum, Rule::Std, "x|y"};' in own
    assert b'#include "x.h"\r\n#include "Gates/own/MC2_AB.h"\r\n#if W' in reader.read_bytes()
    assert tg.check(root) == []
    text = reader.read_bytes()
    tg.give_new_rows_own_headers(root)   # a second run changes nothing
    assert reader.read_bytes() == text


def test_write_puts_a_gate_without_a_header_in_the_shared_index(tmp_path, monkeypatch):
    """The merge runs --write: a branch from before Gates/own/ lands with its gate in the index."""
    monkeypatch.setattr(grg, "write_all", lambda root, doc: [])
    root = _own_tree(tmp_path, gate("MC2_OLD"), gate("MC2_OWN"))
    tg._write(root, tg.own_rel("MC2_OWN"), "stale")
    assert tg.write_index(root) == 0
    index = (tmp_path / "Gates" / "gate_index.gen.h").read_text(encoding="utf-8")
    assert '"MC2_OLD"' in index and '"MC2_OWN"' not in index and "kGateCount = std::size(kIndex);" in index
    assert tg.own_names(root) == {"MC2_OWN"}


def test_the_header_of_a_removed_gate_is_flagged_then_deleted(tmp_path, monkeypatch):
    monkeypatch.setattr(grg, "write_all", lambda root, doc: [])
    monkeypatch.setattr(grg, "check_all", lambda root, doc: [])
    root = _own_tree(tmp_path)
    tg._write(root, tg.own_rel("MC2_GONE"), "x")
    assert any("MC2_GONE.h: the table has no such gate" in f for f in tg.check(root))
    tg.write_index(root)
    assert tg.own_names(root) == set() and tg.check(root) == []


def test_two_branches_adding_a_row_at_one_spot_keep_both(tmp_path):
    """The committed .gitattributes merges the authored row files by keeping both sides' lines."""
    import subprocess
    import console_child

    def git(*a):
        return console_child.run_console(subprocess.run, ["git", "-C", str(tmp_path), "-c", "user.name=t", "-c", "user.email=t@t", *a],
                                         check=True, capture_output=True, text=True).stdout

    git("init", "-q", "-b", "main")
    (tmp_path / ".gitattributes").write_bytes(Path(REPO, ".gitattributes").read_bytes())
    rows = tmp_path / "Gates" / "gate_rows_0.inc"
    rows.parent.mkdir()
    rows.write_text("A\nD\n", encoding="utf-8")
    git("add", "-A")
    git("commit", "-qm", "base")
    for branch, row in (("one", "C\n"), ("two", "B\n")):
        git("switch", "-qc", branch, "main")
        rows.write_text("A\n" + row + "D\n", encoding="utf-8")
        git("commit", "-qam", branch)
    git("cherry-pick", "one")
    assert sorted(rows.read_text(encoding="utf-8").split()) == ["A", "B", "C", "D"]


def test_check_flags_an_unsorted_table(tmp_path):
    root = _tree(tmp_path)
    p = tmp_path / "Gates" / "gate_table.json"
    d = json.loads(p.read_text(encoding="utf-8"))
    d["gates"].reverse()
    p.write_text(json.dumps(d), encoding="utf-8")
    assert any("sorted" in f for f in tg.check(root))


def test_the_committed_table_is_consistent():
    assert tg.check(tg.ROOT) == []


def test_exclusive_lower_bound_survives_the_json_round_trip():
    g = gate("MC2_X_RADIUS", kind="Float", rule="Prefix", default=0.6,
             range={"lo": 0, "hi": 1, "clamp": False, "loExclusive": True})
    (row,) = tg.rows_from_json(doc_of(g))
    assert row["range"] == ("rangeAbove", 0, 1)


def test_top_level_args_ignores_commas_in_strings_and_calls():
    assert tg._top_level_args('G("MC2_X", Bool, false, "o", "", "a, b (c) d"') == 6
    assert tg._top_level_args('L(Presence, "MC2_X", Bool, false, "o", "", "d", passthrough | range(0.0, 1.0)') == 8


def test_verified_must_match_the_typed_readers(tmp_path):
    (tmp_path / "code").mkdir()
    (tmp_path / "code" / "a.cpp").write_text(
        'int f() { return mc2::gate::get<"MC2_READ_ME">(); }\n// get<"MC2_IN_A_COMMENT">\n', encoding="utf-8")
    (tmp_path / "Gates").mkdir()
    (tmp_path / "Gates" / "g.cpp").write_text('get<"MC2_INSIDE_GATES">', encoding="utf-8")
    (tmp_path / "code" / "a.inc").write_text('get<"MC2_INCLUDED">()', encoding="utf-8")
    assert tg.typed_readers(str(tmp_path)) == {"MC2_READ_ME", "MC2_INCLUDED"}


def test_override_counter_matches_the_using_enum_spelling(tmp_path):
    (tmp_path / "code").mkdir()
    (tmp_path / "code" / "a.cpp").write_text(
        'a = gate::get<"MC2_A", Rule::Presence>(); b = gate::get<"MC2_B", Presence>(); c = gate::get<"MC2_C">();\n',
        encoding="utf-8")
    assert tg.count_overrides(str(tmp_path)) == 2


# ---------------------------------------------------------------------------
# Registry rows and yaml, generated from the table
# ---------------------------------------------------------------------------

HEADER = ("// header\nenum class RendererFeature : int {\n    A = 0,   // MC2_A_GATE\n    B = 1,   // MC2_B_GATE\n    COUNT = 2,\n};\n"
          "static constexpr EnvVarDesc kFeatureTable[] = {\n    OLD ROWS\n};\n\n"
          "static constexpr EnvVarDesc kAuxEnvVars[] = {\n    OLD AUX\n};\n\ninline void dump() {}\n")


def reg(fid, kind="Feature", order=-1, on=False):
    return {"featureId": fid, "kind": kind, "order": order, "defaultOn": on}


def _registry_doc():
    return doc_of(
        gate("MC2_B_GATE", registry=reg("MC2_FEATURE_B", order=1, on=True), doc="second"),
        gate("MC2_A_GATE", registry=reg("MC2_FEATURE_A", order=0), doc='first "quoted"'),
        gate("MC2_Z_TRACE", registry=reg("MC2_TRACE_Z", kind="Trace")),
        gate("MC2_C_TRACE", registry=reg("MC2_TRACE_C", kind="Trace", on=True)),
        gate("MC2_UNREGISTERED"))


def test_header_rows_are_generated_in_enum_order_and_aux_rows_by_name():
    text = grg.patch_header(HEADER, grg.entries(_registry_doc(), []))
    assert text.index('"MC2_FEATURE_A"') < text.index('"MC2_FEATURE_B"')
    assert text.index('"MC2_TRACE_C"') < text.index('"MC2_TRACE_Z"')
    assert "MC2_UNREGISTERED" not in text
    assert 'first \\"quoted\\"' in text
    assert "OLD ROWS" not in text and "OLD AUX" not in text
    assert text.startswith("// header\nenum class RendererFeature") and text.endswith("inline void dump() {}\n")


def test_header_generation_is_idempotent_and_keeps_crlf():
    ents = grg.entries(_registry_doc(), [])
    once = grg.patch_header(HEADER, ents)
    assert grg.patch_header(once, ents) == once
    crlf = grg.patch_header(HEADER.replace("\n", "\r\n"), ents)
    assert "\r\n" in crlf and "\n" not in crlf.replace("\r\n", "")


def test_a_gap_in_the_feature_order_is_refused():
    d = doc_of(gate("MC2_A", registry=reg("MC2_FEATURE_A", order=0)), gate("MC2_C", registry=reg("MC2_FEATURE_C", order=2)))
    with pytest.raises(SystemExit):
        grg.feature_rows(grg.entries(d, []))


def test_rows_without_an_env_var_come_from_the_feature_only_list():
    only = [{"featureId": "MC2_FEATURE_REVERSE_Z", "kind": "Feature", "order": 0, "defaultOn": True, "doc": "always on"}]
    d = doc_of(gate("MC2_B", registry=reg("MC2_FEATURE_B", order=1)))
    text = grg.patch_header(HEADER.replace("// MC2_A_GATE", "// (no env var)").replace("// MC2_B_GATE", "// MC2_B"), grg.entries(d, only))
    assert text.index('"MC2_FEATURE_REVERSE_Z"') < text.index('"MC2_FEATURE_B"')
    assert "nullptr" in text


def test_yaml_is_a_pure_function_of_the_table():
    d = _registry_doc()
    y = grg.render_yaml(d, [])
    assert y == grg.render_yaml(d, [])
    assert y.count("  - name: ") == 5
    assert "registry: {feature_id: MC2_FEATURE_B, kind: Feature, order: 1, default_on: true}" in y
    assert 'doc: "first \\"quoted\\""' in y


def test_the_reader_orders_registry_entries_like_the_generated_header():
    d = _registry_doc()
    entries = gtr.registry_entries_from_text(json.dumps(d), "[]")
    assert list(entries) == ["MC2_A_GATE", "MC2_B_GATE", "MC2_C_TRACE", "MC2_Z_TRACE"]
    assert entries["MC2_B_GATE"]["table"] == "kFeatureTable"
    assert entries["MC2_Z_TRACE"]["table"] == "kAuxEnvVars"


def test_the_reader_refuses_a_torn_or_inconsistent_table():
    good = json.dumps(_registry_doc())
    for bad in (good[:40], '{"version": 1, "gates": []}'):
        with pytest.raises(gtr.GateTableError):
            gtr.registry_entries_from_text(bad, "[]")


def test_the_committed_header_and_yaml_are_current():
    d = gtr.load_table(tg.ROOT)
    assert grg.check_all(tg.ROOT, d) == []


def test_the_reader_refuses_a_missing_feature_only_list_a_gap_in_the_order_and_unsorted_names():
    good = json.dumps(_registry_doc())
    with pytest.raises(gtr.GateTableError):
        gtr.registry_entries_from_text(good)                     # reverse-Z would be silently dropped
    assert gtr.registry_entries_from_text(good, None, without_only=True)
    gap = doc_of(gate("MC2_A", registry=reg("MC2_FEATURE_A", order=0)), gate("MC2_C", registry=reg("MC2_FEATURE_C", order=2)))
    with pytest.raises(gtr.GateTableError):
        gtr.registry_entries_from_text(json.dumps(gap), "[]")
    unsorted = _registry_doc()
    unsorted["gates"].reverse()
    with pytest.raises(gtr.GateTableError):
        gtr.registry_entries_from_text(json.dumps(unsorted), "[]")


def test_enum_names_are_emitted_and_checked_against_the_table():
    ents = grg.entries(_registry_doc(), [])
    text = grg.patch_header(HEADER, ents)
    assert "// [0] A" in text and "// [1] B" in text
    with pytest.raises(SystemExit):
        grg.patch_header(HEADER.replace("// MC2_B_GATE", "// MC2_SOMETHING_ELSE"), ents)
    with pytest.raises(SystemExit):
        grg.patch_header(HEADER.replace("    B = 1,   // MC2_B_GATE\n", ""), ents)


def test_declared_retirement_keeps_the_seed_historical(tmp_path):
    root = _tree(tmp_path)
    tools_dir = tmp_path / "tools"
    tools_dir.mkdir()
    (tools_dir / "gate_table.seed.json").write_text(json.dumps({"gates": [{"name": "MC2_RETIRED"}]}), encoding="utf-8")
    assert any("seed gate" in f for f in tg.check(root))
    (tmp_path / "Gates" / "retired_names.json").write_text('["MC2_RETIRED"]', encoding="utf-8")
    assert not any("seed gate" in f for f in tg.check(root))


def test_retired_name_cannot_remain_a_live_gate(tmp_path):
    root = _tree(tmp_path)
    tools_dir = tmp_path / "tools"
    tools_dir.mkdir()
    (tools_dir / "gate_table.seed.json").write_text(json.dumps({"gates": [{"name": "MC2_A"}]}), encoding="utf-8")
    (tmp_path / "Gates" / "retired_names.json").write_text('["MC2_A"]', encoding="utf-8")
    assert any("retired gate(s) still" in f for f in tg.check(root))


def test_linked_worktree_check_build_stays_inside_lane(tmp_path, monkeypatch):
    # Git metadata may live in a different checkout: never use it for builds.
    outside = tmp_path / "other_checkout" / ".git" / "gate_build"
    monkeypatch.setattr(tg.subprocess, "run", lambda *a, **kw: type("Result", (), {
        "returncode": 0, "stdout": str(outside)})())
    root = tmp_path / "lane"
    result = Path(tg.persistent_build_dir(str(root)))
    assert result.is_relative_to(root)
    assert result.is_dir()
    assert tg.persistent_build_dir(str(root)) == str(result)
    assert not outside.exists()


def test_authored_table_paths_follow_include_order(tmp_path):
    gates = tmp_path / "Gates"
    gates.mkdir()
    table = gates / "gate_table.cpp"
    table.write_text('#include "gate_table_dsl.h"\n#include "gate_rows_2.inc"\n'
                     '#include "gate_rows_0.inc"\n', encoding="utf-8")
    assert tg.authored_table_paths(str(tmp_path)) == [
        str(table), str(gates / "gate_rows_2.inc"), str(gates / "gate_rows_0.inc")]


def test_sync_verified_refuses_a_missing_fragment(tmp_path):
    gates = tmp_path / "Gates"
    gates.mkdir()
    (gates / "gate_table.cpp").write_text('#include "gate_rows_0.inc"\n', encoding="utf-8")
    with pytest.raises(FileNotFoundError):
        for path in tg.authored_table_paths(str(tmp_path)):
            tg._sync_verified_file(path, set())


def test_sync_verified_updates_fragments_without_changing_wrapper(tmp_path, monkeypatch):
    gates = tmp_path / "Gates"
    gates.mkdir()
    table = gates / "gate_table.cpp"
    wrapper = b'#include "gate_table_dsl.h"\r\n#include "gate_rows_0.inc"\r\n#include "gate_rows_1.inc"\r\n'
    table.write_bytes(wrapper)
    first = gates / "gate_rows_0.inc"
    second = gates / "gate_rows_1.inc"
    first.write_bytes(b'G("MC2_A", Bool, false, "code", "", "doc"),\r\n')
    second.write_bytes(b'L(Presence, "MC2_B", Bool, false, "code", "", "doc", passthrough | verified),\n')
    monkeypatch.setattr(tg, "typed_readers", lambda root: {"MC2_A"})
    monkeypatch.setattr(tg, "build_gate_dump", lambda *args: "dump")
    monkeypatch.setattr(tg.subprocess, "run", lambda *a, **kw: type("Result", (), {
        "returncode": 0, "stdout": "{}\n"})())
    monkeypatch.setattr(tg, "write_index", lambda root: 0)
    monkeypatch.setattr(tg, "give_new_rows_own_headers", lambda root: None)
    assert tg.sync_verified(str(tmp_path)) == 0
    assert table.read_bytes() == wrapper
    assert first.read_bytes() == b'G("MC2_A", Bool, false, "code", "", "doc", verified),\r\n'
    assert second.read_bytes() == b'L(Presence, "MC2_B", Bool, false, "code", "", "doc", passthrough),\n'
    assert tg.sync_verified(str(tmp_path)) == 0
    assert tg._sync_verified_file(str(first), {"MC2_A"}) == 0


def test_rebuild_check_judges_drift_only_by_a_clean_build(tmp_path, monkeypatch):
    """12-17 wt-pool-02: the kept scratch/gate-dump-check exe (02:13) was never relinked after a row was added (MSBuild: up to date), so a
    consistent table read as drift and refused a push. A mismatch wipes the kept build dir and rebuilds once; only a clean build's
    disagreement fails."""
    root = _tree(tmp_path)
    monkeypatch.setattr(grg, "check_all", lambda r, d: [])     # the fixture tree has no registry files; this test is the rebuild stage
    want = (Path(root) / tg.TABLE_JSON_REL).read_text(encoding="utf-8")
    kept = tmp_path / "kept-build"
    kept.mkdir()
    (kept / "stale.obj").write_text("old", encoding="utf-8")
    monkeypatch.setattr(tg, "persistent_build_dir", lambda r: str(kept))
    monkeypatch.setattr(tg, "build_gate_dump", lambda r, td: "stale" if (Path(td) / "stale.obj").exists() else "fresh")
    drift = {"fresh": want}
    monkeypatch.setattr(tg.subprocess, "run", lambda argv, **kw: type("R", (), {"returncode": 0, "stdout": drift.get(argv[0], "{}\n")})())
    assert tg.check(root, rebuild=True) == []
    assert not (kept / "stale.obj").exists()
    drift["fresh"] = "{}\n"                      # a clean build that still disagrees is real drift
    assert any("differs from what the compiled table emits" in f for f in tg.check(root, rebuild=True))
