"""Finish-check speed/robustness pieces from the merge-path RCA: row deadlines, the shared contracts baseline, a bounded pool wait."""
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "tools"))
import lane_finish_check as finish  # noqa: E402
import make_wt  # noqa: E402


def test_run_kills_a_row_past_its_deadline_and_reads_no_verdict(tmp_path, monkeypatch):
    monkeypatch.setattr(finish, 'RUN_TIMEOUT_S', 1)
    rc, out = finish.run(tmp_path, [sys.executable, '-c', 'import time; time.sleep(60)'], tmp_path / 'pytest.log')
    assert rc == finish.TIMEOUT_RC and 'TIMEOUT' in out
    assert finish.failures('pytest', rc, out) == ['<runner>']
    rc, out = finish.run(tmp_path, [sys.executable, '-c', 'print(1)'], tmp_path / 'ok.log')
    assert (rc, out.strip()) == (0, '1')


def test_shared_contracts_baseline_serves_a_later_lane_at_the_same_main_sha(tmp_path, monkeypatch):
    monkeypatch.setattr(finish, 'RECEIPTS', tmp_path)
    base = 'c' * 40
    failed = ['scripts_tests\nscripts/tests/test_a.py::test_x', 'tools_tests\ntools/t.py::test_y']
    assert finish.shared_baseline_hit(base, 'contracts', ['scripts_tests']) is None
    finish.shared_baseline_store(base, 'contracts', ['scripts_tests', 'tools_tests'], failed, tmp_path / 'tree')
    failures, tree = finish.shared_baseline_hit(base, 'contracts', ['scripts_tests'])
    assert failures == [failed[0]] and tree == str(tmp_path / 'tree')           # only the rows asked for
    assert finish.shared_baseline_hit(base, 'contracts', ['scripts_tests', 'kit_art']) is None   # a row never run on base is not served
    assert finish.shared_baseline_hit('d' * 40, 'contracts', ['scripts_tests']) is None         # another main SHA is another baseline
    finish.shared_baseline_store(base, 'contracts', ['scripts_tests'], ['<runner>'], tmp_path)  # an incomplete run is never stored
    assert finish.shared_baseline_hit(base, 'contracts', ['tools_tests']) is not None
    monkeypatch.setattr(finish, '_context', lambda: ['another host'])
    assert finish.shared_baseline_hit(base, 'contracts', ['scripts_tests']) is None
    assert finish.shared_baseline_hit(base, 'pytest', ['scripts/tests/test_a.py::test_x']) is None   # pytest is never shared


def test_baseline_check_reuses_the_shared_contracts_baseline_without_a_tree(tmp_path, monkeypatch):
    monkeypatch.setattr(finish, 'RECEIPTS', tmp_path)
    monkeypatch.setattr(finish, 'baseline_receipt', lambda base, kind: None)
    monkeypatch.setattr(finish, 'baseline_tree', lambda *a: (_ for _ in ()).throw(AssertionError('no tree claimed on a hit')))
    base = 'e' * 40
    finish.shared_baseline_store(base, 'contracts', ['scripts_tests'], ['scripts_tests\nscripts/tests/test_a.py::test_x'], tmp_path)
    previous, tree, receipt = finish.baseline_check(tmp_path, base, 'contracts', ['scripts_tests'])
    assert previous == ['scripts_tests\nscripts/tests/test_a.py::test_x'] and receipt.endswith('contracts.json')


def test_wait_claim_waits_out_a_busy_pool_but_not_other_failures(monkeypatch):
    answers = iter([SystemExit('claim: all 6 pool roots are busy (dirty, claimed or unmerged); run x'), '/root'])

    def claim(name, base=None, **kw):
        a = next(answers)
        if isinstance(a, BaseException):
            raise a
        return a
    monkeypatch.setattr(make_wt, 'claim', claim)
    import time
    monkeypatch.setattr(time, 'sleep', lambda s: None)
    assert make_wt.wait_claim('n', 'b' * 40) == '/root'
    monkeypatch.setattr(make_wt, 'claim', lambda *a, **k: (_ for _ in ()).throw(SystemExit('claim: cannot locate the shared git directory')))
    with pytest.raises(SystemExit):
        make_wt.wait_claim('n', 'b' * 40)


def test_maintools_is_a_cache_covered_root():
    import configure_ninja
    assert configure_ninja.root_in_fixed_list("A:/Games/mc2-maintools")      # lane_merge verify builds there; it must not be a cold rebuild
    assert not configure_ninja.root_in_fixed_list("G:/mc2-tmp/ad-hoc-worktree")


def test_verify_module_selection_drops_list_notes(tmp_path):
    import lane_merge
    (tmp_path / "t.py").write_text("")
    listing = "ROW INPUTS: x\nUNMAPPED (nightly): scripts/configure_ninja.py\nt.py\nmissing.py\n"
    assert lane_merge.selected_modules(listing, str(tmp_path)) == ["t.py"]
