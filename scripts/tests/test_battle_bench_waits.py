"""run_battle_bench holds neither the graphics card nor the folder while it waits, and never waits for ever (launch queue, second reader, 12-22)."""
import contextlib
from pathlib import Path
import sys
from types import SimpleNamespace

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import profile_4k  # noqa: E402
import run_battle_bench as bench  # noqa: E402


class World:
    """A fake clock, card and install folder; `folder_free_at` = when the other run gives the folder back."""

    def __init__(self, monkeypatch, folder_free_at=0.0, card_free_at=0.0, batch=False):
        self.now, self.card, self.folder, self.log = 1000.0, batch, False, []
        self.folder_free_at, self.card_free_at, self.batch = 1000.0 + folder_free_at, 1000.0 + card_free_at, batch
        self.card_idle_s = 0.0
        monkeypatch.setattr(bench.time, "monotonic", lambda: self.now)
        monkeypatch.setattr(bench.time, "time", lambda: self.now)
        monkeypatch.setattr(bench.time, "sleep", lambda s: self.go(s))
        for name in ("holds", "holds_alone", "exclusive_window", "shared_window"):
            monkeypatch.setattr(bench.host_lease, name, getattr(self, name))
        monkeypatch.setattr(bench.host_lease, "acquire", self.acquire)
        monkeypatch.setattr(bench.deploy_lease, "wait_free", self.wait_free)
        monkeypatch.setattr(bench.deploy_lease, "acquire_lease_waiting", self.lock_folder)
        monkeypatch.setattr(bench.deploy_lease, "release_lease", lambda f: setattr(self, "folder", False))

    def go(self, seconds):
        self.now += seconds
        self.card_idle_s += seconds if self.card and not self.folder and not self.batch else 0

    def holds(self):
        return self.card

    def holds_alone(self):
        return self.card and not self.batch

    @contextlib.contextmanager
    def exclusive_window(self, label, timeout_s=None, queued=None):
        self.acquire(label, timeout_s=timeout_s, queued=queued)
        try:
            yield
        finally:
            self.card = self.batch

    @contextlib.contextmanager
    def shared_window(self):
        try:
            yield
        finally:
            self.card = self.batch

    def acquire(self, label, timeout_s=None, queued=None):
        if self.card:
            return
        self.log.append(("queued", queued))
        if self.card_free_at > self.now + timeout_s:
            self.go(timeout_s)
            raise bench.host_lease.HostLeaseBusy("gave up: host game lease")
        self.go(max(0.0, self.card_free_at - self.now))
        self.card = True

    def _wait(self, seconds):
        if self.folder_free_at > self.now + seconds:
            self.go(seconds)
            raise bench.deploy_lease.FolderBusy("folder is busy")
        self.go(max(0.0, self.folder_free_at - self.now))

    def wait_free(self, folder, seconds):
        self._wait(seconds)

    def lock_folder(self, folder, label, seconds):
        self._wait(seconds)
        self.folder = True


@pytest.mark.parametrize("exclusive", [True, False])
def test_the_card_does_not_stand_still_while_a_bench_waits_for_its_folder(monkeypatch, exclusive):
    world = World(monkeypatch, folder_free_at=1500)
    assert bench.with_card_and_install("bench", "C:/install", lambda: (world.card, world.folder), exclusive=exclusive) == (True, True)
    assert world.card_idle_s == 0
    assert not world.card and not world.folder


def test_a_folder_that_is_taken_in_between_costs_the_card_ten_seconds_and_not_the_place_in_the_line(monkeypatch):
    world = World(monkeypatch)
    monkeypatch.setattr(bench.deploy_lease, "wait_free", lambda folder, s: world.log.append("look") or (len(world.log) > 2 and world._wait(s)))
    world.folder_free_at = 1000.0 + 900
    assert bench.with_card_and_install("bench", "C:/install", lambda: "ran") == "ran"
    assert world.card_idle_s == bench.FOLDER_GRACE_S
    assert {q for q in world.log if q != "look"} == {("queued", 1000.0)}


@pytest.mark.parametrize("never", ["folder_free_at", "card_free_at"])
def test_a_bench_that_never_gets_both_ends_with_the_reason(monkeypatch, never):
    world = World(monkeypatch, **{never: 1e9})
    with pytest.raises((bench.host_lease.HostLeaseBusy, bench.deploy_lease.FolderBusy)):
        bench.with_card_and_install("bench", "C:/install", lambda: pytest.fail("not launched"), limit_s=3600)
    assert world.now <= 1000 + 3600 + 5 and world.card_idle_s == 0


def test_inside_a_batch_the_card_is_not_the_benchs_to_give_back(monkeypatch):
    world = World(monkeypatch, folder_free_at=100, batch=True)
    assert bench.with_card_and_install("bench", "C:/install", lambda: "ran", exclusive=False) == "ran" and world.card


def test_a_run_that_began_is_not_repeated(monkeypatch):
    World(monkeypatch)
    ran = []

    def run():
        ran.append(1)
        raise bench.host_lease.HostLeaseBusy("the batch ended before its launch")
    with pytest.raises(bench.host_lease.HostLeaseBusy):
        bench.with_card_and_install("bench", "C:/install", run)
    assert ran == [1]


@pytest.mark.parametrize("batch, held_s", [(False, bench.FOLDER_GRACE_S), (True, bench.INSTALL_WAIT_S)])
def test_a_timing_capture_gives_the_card_back_when_somebody_took_its_folder(monkeypatch, batch, held_s):
    """profile_4k held the card, the timing reservation and the build freeze through a wait of up to 120 s for its folder. Now a run_one that does not
    get the folder at once lets go of all three (QuietLost) and starts over. In a batch the card is not its own to give back."""
    world = World(monkeypatch, folder_free_at=1e9, batch=batch)
    world.card = True
    with pytest.raises(profile_4k.QuietLost, match="taken while"):
        with profile_4k.locked_install(Path("C:/install"), bench.host_lease):
            pytest.fail("the folder was not free")
    assert world.now == 1000 + held_s and not world.folder


@pytest.mark.parametrize("in_batch", [False, True])
def test_a_timing_capture_waits_for_its_folder_before_it_asks_for_the_card(monkeypatch, tmp_path, in_batch):
    world, seen = World(monkeypatch, folder_free_at=100, batch=in_batch), []
    args = SimpleNamespace(quiet_wait_s=600, drain_wait_s=10, sha="x", gpu="2070")

    @contextlib.contextmanager
    def capture_lease(tag, wait_s, remaining):
        seen.append(("card asked at", world.now))
        yield
    monkeypatch.setattr(profile_4k, "time", bench.time)
    monkeypatch.setattr(profile_4k, "capture_lease", capture_lease)
    monkeypatch.setattr(profile_4k, "capture_one", lambda *a, **k: None)
    profile_4k.run_one(args, "mc2_10", tmp_path / "run", tmp_path / "mc2.exe", {}, None, out=tmp_path, scenario={}, exe_hash="f" * 64, size=(1, 1), cores=[0],
                       quiet_pct=0, timing=True, stable_clocks=False, lease=bench.host_lease, gate={"runs": 0, "passed": 0})
    assert seen == [("card asked at", 1000.0 if in_batch else 1100.0)] and world.card_idle_s == 0


def test_a_run_that_has_the_card_never_waits_for_a_folder_without_end(monkeypatch):
    world = World(monkeypatch, folder_free_at=1e9)
    with pytest.raises(bench.deploy_lease.FolderBusy):
        with bench.hold_install("C:/install"):
            pytest.fail("the folder was not free")
    assert world.now <= 1000 + bench.INSTALL_WAIT_S
