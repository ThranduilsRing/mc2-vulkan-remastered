"""merge-1221-153327: a contracts row queued on the build-token pool printed one line, then the row watchdog killed it as HANG at 180 s.
A queued pooled build must print a heartbeat the watchdog counts as output, and a wait past the cap must fail as STARVATION, not HANG."""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
import build_tokens  # noqa: E402
import row_watchdog  # noqa: E402


def _long_wait(tmp_path, monkeypatch, cap_s, release_at=None):
    """Hold the whole pool, queue a pooled build on a fake clock, and run the real Silence detector (180 s) over what it prints.
    -> (tokens or the BuildTokenStarvation, printed lines, fake times the watchdog called HANG, fake seconds elapsed)."""
    monkeypatch.setenv("MC2_BUILD_TOKEN_STARVE_S", str(cap_s))
    now = [0.0]
    clock = lambda: now[0]  # noqa: E731
    sil = row_watchdog.Silence(1, limit=180, clock=clock, sample=lambda pid: (frozenset({1}), 0.0))   # idle tree: no CPU, no churn
    lines, hangs = [], []
    blocker = build_tokens.acquire(2, total=2, directory=str(tmp_path))

    def fake_print(msg, **_):
        lines.append(msg)
        if not row_watchdog.HEARTBEAT_RE.match(msg):
            sil.output()

    def fake_sleep(s):
        now[0] += s
        if sil.poll() is not None:
            hangs.append(now[0])
        if release_at is not None and now[0] >= release_at:
            blocker.close()

    monkeypatch.setattr(build_tokens, "print", fake_print, raising=False)
    try:
        got = build_tokens._pooled_acquire(2, "mc2_tests", total=2, directory=str(tmp_path), poll_s=2.0, clock=clock, sleep=fake_sleep)
    except build_tokens.BuildTokenStarvation as ex:
        got = ex
    finally:
        blocker.close()
    return got, lines, hangs, now[0]


def test_long_token_wait_is_never_a_hang_and_starves_loud_past_the_cap(tmp_path, monkeypatch):
    got, lines, hangs, elapsed = _long_wait(tmp_path, monkeypatch, cap_s=1200)
    assert hangs == []                                       # 20 min queued, the 180 s watchdog never fired
    assert isinstance(got, build_tokens.BuildTokenStarvation)
    assert 1200 <= elapsed < 1210
    beats = [ln for ln in lines if ln.startswith("[build-tokens] still queued for mc2_tests (2/2 busy, waited ")]
    assert len(beats) >= 1200 // 30 - 1                      # one every ~30 s
    assert lines[0].startswith("[build-tokens] host pool of 2 jobs is busy; queued for mc2_tests")
    assert lines[-1].startswith("[build-tokens] BUILD-TOKEN STARVATION: mc2_tests queued 1200s") and "cap 1200s" in lines[-1]
    assert not row_watchdog.HEARTBEAT_RE.match(beats[0])      # the watchdog counts the heartbeat as real output


def test_token_wait_under_the_cap_is_admitted(tmp_path, monkeypatch):
    got, _, hangs, elapsed = _long_wait(tmp_path, monkeypatch, cap_s=1200, release_at=600)
    try:
        assert hangs == [] and len(got) == 2 and 600 <= elapsed < 1200
    finally:
        got.close()


def test_without_heartbeat_the_same_wait_would_hang(tmp_path, monkeypatch):
    """Control: the detector really fires on a silent queue (the pre-fix behaviour), so the first test proves something."""
    monkeypatch.setattr(build_tokens, "HEARTBEAT_S", 10_000.0)
    monkeypatch.setattr(build_tokens.acquire, "__kwdefaults__", {**build_tokens.acquire.__kwdefaults__, "heartbeat_s": 10_000.0})
    _, _, hangs, _ = _long_wait(tmp_path, monkeypatch, cap_s=400)
    assert hangs and hangs[0] <= 190


def test_starve_limit_env(monkeypatch):
    monkeypatch.setenv("MC2_BUILD_TOKEN_STARVE_S", "0")
    assert build_tokens.starve_limit() is None
    monkeypatch.setenv("MC2_BUILD_TOKEN_STARVE_S", "junk")
    assert build_tokens.starve_limit() == build_tokens.STARVE_S
    monkeypatch.delenv("MC2_BUILD_TOKEN_STARVE_S")
    assert build_tokens.starve_limit() == 1200.0
