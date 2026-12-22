"""Fixtures for lanes.py job states, stale filtering, heartbeats and the handback checker."""

from datetime import datetime, timedelta, timezone
import json
import os
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import lanes  # noqa: E402

FILTER = ('This content was flagged for possible cybersecurity risk. If this seems wrong, try rephrasing '
          'your request.')
DECLINED = ('Stopped before making changes. I can help apply the build-ticket limits to the current launcher. '
            'I can\u2019t implement or verify interception of legacy clients\u2019 commands on the shared host.\n'
            '- Local commit, lint, and deployment \u2014 NOT RUN.')
QUESTION = ('Stopped before editing or running proofs. `main-green-1` and `origin/main` both point to '
            '`0564e7e38`, 1,928 commits beyond the assigned base `12eec0e49`. The worktree is clean and the '
            'slot remains claimed pending base confirmation.')


@pytest.mark.parametrize('text,status,expected', [
    (FILTER, 'completed', 'REFUSED'),
    (DECLINED, 'completed', 'REFUSED'),
    (QUESTION, 'completed', 'ASKED'),
    ('Done. Which option would you like me to take?', 'completed', 'ASKED'),
    ('Implemented the fix, hand back at abc1234. All proofs ran.', 'completed', 'DONE'),
    ('anything', 'failed', 'FAILED'),
])
def test_classify(text, status, expected):
    assert lanes.classify_result(text, status) == expected


def test_long_done_mentioning_cannot_is_not_refused():
    text = 'Implemented. ' + 'detail. ' * 400 + 'The old path cannot implement batching; replaced it.'
    assert lanes.classify_result(text) == 'DONE'


def make(tmp_path):
    ops = tmp_path / 'ops'
    (ops / 'state').mkdir(parents=True)
    return lanes.Lanes(ops, jobs=tmp_path / 'jobs')


def row(name, state, at, job=None, **extra):
    return dict(job=job or f'task-x-{name}', name=name, worktree='W', branch='b', at=at.isoformat(),
                state=state, **extra)


def test_ghost_and_stall_health(tmp_path):
    created = datetime.now(timezone.utc) - timedelta(minutes=30)
    at = datetime.now(timezone.utc)
    assert lanes.live_health('SUBMITTED', created, str(tmp_path / 'none.log'), None, at) == 'GHOST'
    assert lanes.live_health('SUBMITTED', at - timedelta(seconds=60), None, None, at) == 'SUBMITTED'
    log = tmp_path / 'j.log'
    log.write_text('x')
    os.utime(log, (at.timestamp() - 25 * 60,) * 2)
    assert lanes.live_health('RUNNING', created, str(log), None, at) == 'STALL'
    os.utime(log, (at.timestamp() - 5 * 60,) * 2)
    assert lanes.live_health('RUNNING', created, str(log), None, at) == 'RUNNING'


def test_stale_failed_hidden_from_brief(tmp_path, capsys):
    lanes_ = make(tmp_path)
    old = datetime.now(timezone.utc) - timedelta(days=6)
    fresh = datetime.now(timezone.utc) - timedelta(hours=1)
    lanes_.record(row('old-fail-1', 'FAILED', old))
    lanes_.record(row('new-refused-1', 'REFUSED', fresh))
    lanes_.status(brief=True)
    out = capsys.readouterr().out
    assert 'old-fail-1' not in out and 'new-refused-1' in out and '1 stale/acked hidden' in out
    lanes_.ack('new-refused-1')
    capsys.readouterr()
    lanes_.status(brief=True)
    assert 'new-refused-1' not in capsys.readouterr().out


def test_heartbeat_stall(tmp_path, capsys):
    lanes_ = make(tmp_path)
    lanes_.hb('merge-a', 'merging x')
    lanes_.hb('sonnet-1', 'building')
    stale = lanes_.hbdir / 'sonnet-1'
    old = datetime.now().timestamp() - 21 * 60
    os.utime(stale, (old, old))
    states = {beat['name']: beat['state'] for beat in lanes_.heartbeats()}
    assert states == {'merge-a': 'OK', 'sonnet-1': 'STALL'}
    lanes_.status(brief=True)
    assert 'STALL' in capsys.readouterr().out
    lanes_.hb('sonnet-1', 'done')
    assert not stale.exists()


def test_ghost_launched_line_without_row(tmp_path):
    lanes_ = make(tmp_path)
    local = datetime.now().astimezone() - timedelta(minutes=15)
    lanes_.queue.write_text(f'{local:%H:%M} LANE ghost-lane-3 LAUNCHED (Sonnet, slot01)\n'
                            f'{local:%H:%M} LANE known-1 LAUNCHED\n', encoding='utf-8')
    lanes_.record(row('known-1', 'RUNNING', datetime.now(timezone.utc)))
    assert lanes_.ghosts() == ['ghost-lane-3']
    lanes_.hb('ghost-lane-3', 'alive')
    assert lanes_.ghosts() == []


GOOD = ('Hand back at {tip}.\n- PASS unit tests log {log}\n'
        '- fps 4.1 ms MEASURED quiet-host timing-results/mc2_01-abcdef0123456789abcdef.json\n')
BAD_RESULT = ('Hand back at deadbee.\n- PASS smoke, all green\n- frame 3.2 ms MEASURED\n'
              '- proof montage G:/nowhere/proof.png\n')


def test_handback_checker_good_and_bad(tmp_path):
    log = tmp_path / 'unit.log'
    log.write_text('ok')
    good = GOOD.format(tip='abc1234', log=log.as_posix())
    exists = lambda p: Path(p).exists() or p.startswith('timing-results/')  # noqa: E731
    problems = lanes.check_handback(good, 'abc1234', 'W', 'b', on_branch=lambda t: True, exists=exists)
    assert problems == [] and lanes.verdict_text(problems) == 'CHECKED'
    problems = lanes.check_handback(BAD_RESULT, 'deadbee', 'W', 'b', on_branch=lambda t: False, exists=exists)
    text = lanes.verdict_text(problems)
    assert text.startswith('CLAIMS-UNVERIFIED(4)')
    assert 'not on branch' in text and 'PASS row without' in text and 'quiet-host' in text \
        and 'G:/nowhere/proof.png' in text
    assert any('no tip' in p for p in lanes.check_handback('x', '', 'W', 'b'))


def test_contended_perf_number_is_a_warning_not_unverified():
    """Owner 12-17 11:49: a timing taken on a contended GPU is a warning, not a fail; labelled CONTENDED it is an honest claim."""
    text = 'Hand back at abc1234.\n- Terrain 3.3 ms MEASURED CONTENDED (merge-gate-1 pid 42 on the XTX)\n'
    assert lanes.check_handback(text, 'abc1234', 'W', 'b', on_branch=lambda t: True, exists=lambda p: False) == []
    unlabelled = 'Hand back at abc1234.\n- Terrain 3.3 ms MEASURED\n'
    assert any('quiet-host' in p for p in lanes.check_handback(unlabelled, 'abc1234', 'W', 'b', on_branch=lambda t: True,
                                                                exists=lambda p: False))


def test_collect_end_to_end(tmp_path, monkeypatch, capsys):
    lanes_ = make(tmp_path)
    created = datetime.now(timezone.utc) - timedelta(minutes=5)
    lanes_.record(row('box-enforce-1', 'SUBMITTED', created, job='task-a-b'))

    def fake_cx(*args, timeout=30):
        out = {'status': json.dumps({'job': {'status': 'completed', 'createdAt': created.isoformat()}}),
               'result': json.dumps({'storedJob': {'result': {'rawOutput': DECLINED}}})}[args[0]]
        return type('R', (), dict(returncode=0, stdout=out, stderr=''))()

    monkeypatch.setattr(lanes_, 'cx', fake_cx)
    monkeypatch.setattr(lanes, 'git', lambda *a: '')
    assert lanes_.poll() == 1
    assert 'REFUSED box-enforce-1' in capsys.readouterr().out
    assert lanes_.latest()['box-enforce-1']['state'] == 'REFUSED'
    assert lanes_.poll() == 0  # never re-reported
    assert 'REFUSED box-enforce-1' in lanes_.queue.read_text(encoding='utf-8')


def test_reclassify_legacy_done_and_failed(tmp_path, monkeypatch, capsys):
    lanes_ = make(tmp_path)
    fresh = datetime.now(timezone.utc) - timedelta(hours=2)
    for name, text, state in (('box-enforce-1', DECLINED, 'DONE'), ('main-green-1', QUESTION, 'DONE'),
                              ('race-fix-1', FILTER, 'FAILED')):
        path = tmp_path / f'{name}.md'
        path.write_text(text, encoding='utf-8')
        lanes_.record(row(name, state, fresh, result=str(path), tip='abc1234'))
    lanes_.poll()
    states = {name: r['state'] for name, r in lanes_.latest().items()}
    assert states == {'box-enforce-1': 'REFUSED', 'main-green-1': 'ASKED', 'race-fix-1': 'REFUSED'}


@pytest.mark.parametrize('note', ['done', 'DONE: pushed fdaca5873d', 'DONE pushed 3f8ec0715d', 'done; handing back'])
def test_heartbeat_removed_by_any_done_note(tmp_path, note):
    lanes_ = make(tmp_path)
    lanes_.hb('merge-x', 'merging')
    assert (lanes_.hbdir / 'merge-x').exists()
    lanes_.hb('merge-x', note)
    assert not (lanes_.hbdir / 'merge-x').exists()


def test_heartbeat_not_removed_by_working_notes(tmp_path):
    lanes_ = make(tmp_path)
    for note in ('verify running', 'building', 'undone work', ''):
        lanes_.hb('merge-y', note)
        assert (lanes_.hbdir / 'merge-y').exists()
