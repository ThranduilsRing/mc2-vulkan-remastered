"""Synthetic Git regression: blob changes invalidate coverage, EMPTY never covers."""
import subprocess
from pathlib import Path

from coverage_ledger import Ledger, helpers


def test_blob_coverage_feed_and_empty(tmp_path):
    repo = tmp_path / 'repo'
    repo.mkdir()
    def git(*args):
        return subprocess.check_output(['git', '-C', str(repo), *args])
    git('init', '-q')
    def commit():
        git('add', 'a.cpp', 'a.h', 'new.cpp')
        git('-c', 'user.name=Test', '-c', 'user.email=test@example.invalid', 'commit', '-qm', 'fixture')
        git('update-ref', 'refs/remotes/origin/main', 'HEAD')
    for name in ('a.cpp', 'a.h', 'new.cpp'):
        (repo / name).write_text('int value;\n')
    commit()
    ops = tmp_path / 'ops'
    ledger = Ledger(repo, ops, tmp_path / 'ember/queue', helpers('A:/Games/mc2-ops/ember_sweeps.py'))
    blob = ledger.tree()['a.cpp']
    ledger.append([ledger.row('a.cpp', blob, 'defect-notools', 'old', 'SEEDED')])
    assert ledger.states('defect-notools')['a.cpp'][1] == 'covered'
    (repo / 'a.cpp').write_text('int changed;\n')
    commit()
    states = ledger.states('defect-notools')
    assert states['a.cpp'][1] == 'stale'
    assert states['new.cpp'][1] == 'never'
    assert ledger.feed('save-load', 10) == 0
    assert all(s == 'covered' for _, s in ledger.states('save-load').values())
    assert all(r['result'] == 'n/a' for r in ledger.rows() if r['pass'] == 'save-load')
    assert ledger.feed('defect-notools', 10, dry=True) > 0
    assert not ledger.queue.exists()
    assert ledger.feed('defect-notools', 10) > 0
    assert ledger.feed('defect-notools', 10) == 0
    outputs = ops / 'reviews/ember'
    outputs.mkdir(parents=True)
    for job in ledger.records():
        (outputs / (job + '.md')).write_text('')
    ledger.collect()
    assert ledger.states('defect-notools')['new.cpp'][1] == 'never'
    for job in ledger.records():
        (outputs / (job + '.md')).write_text('BULK fixture: DEFECT=0 QUESTION=0')
    ledger.collect()
    assert all(s == 'covered' for _, s in ledger.states('defect-notools').values())
    assert ledger.collect() == 0
