"""12-23 (owner 08:43: "It should only be deploying the exe to a lane folder"): a lane place keeps its install, and the next lane there starts from exactly
the seed's state. Every test compares the whole folder, not only the file it changed."""
import contextlib
import json
import os
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "scripts"), str(ROOT / "tools"), str(Path(__file__).parent)]
import console_child  # noqa: E402
import deploy_coherence_gate as gate  # noqa: E402
import deploy_payload as dp  # noqa: E402
import pc_run  # noqa: E402
import slot_lock  # noqa: E402
import standing_install as si  # noqa: E402
from smoke_lib import deploy_lease, paths  # noqa: E402
from test_drive_a_1222 import hidden_change, tree  # noqa: E402
from test_lane_seed_d_1222 import homes, iso  # noqa: E402,F401  (fixtures: two small seeds, and the install tool that uses them)

nt_only = pytest.mark.skipif(os.name != "nt", reason="hardlinks and ChangeTime as on the lanes' drives")


@pytest.fixture(autouse=True)
def registry(monkeypatch, tmp_path):
    """No test sees the real claims. registry({worktree: name}) writes them."""
    store = tmp_path / "registry.json"
    monkeypatch.setenv("MC2_LANE_REGISTRY_PATH", str(store))
    return lambda claims: store.write_text(json.dumps({"lanes": {n: {"name": n, "worktree": w} for w, n in claims.items()}}), encoding="utf-8")


@pytest.fixture
def place(iso, homes, monkeypatch, tmp_path):  # noqa: F811
    """A standing install that lane-1 got, new, and the seed beside it."""
    a, d = homes
    monkeypatch.setattr(deploy_lease, "LEASE_REGISTRY_PATH", tmp_path / "leases.json")
    monkeypatch.setattr(si, "CRASH_ROOT", str(tmp_path / "crashes"))
    iso.main(["--copy-seed", "--from", str(a), "--to", str(d)])
    install = d.parent / "pc-lane-06"

    def get(lane="lane-1"):
        assert iso.main(["--from", str(d), "--to", str(install), "--for", lane]) == 0
        return install
    get.seed, get.path, get.crashes = d, install, tmp_path / "crashes"
    get()
    return get


def content(root):
    return {p.relative_to(root).as_posix(): (p.read_bytes(), p.stat().st_mtime_ns) for p in sorted(root.rglob("*"))
            if p.is_file() and p.name not in si.OWN and not p.name.startswith((".lane-", ".seed-"))}


def clean(place):
    return si.differences(place.path, place.seed) == [] and not (place.path / si.MARKER).exists()


@nt_only
def test_the_next_lane_finds_the_seeds_state_whatever_the_last_one_left(place):
    install, seed_before, new = place.path, content(place.seed), content(place.path)
    dp.replace_file(tree(install, {"new.tmp": b"another build"}) / "new.tmp", install / "mc2.exe")
    (install / "stock.fst").unlink()                                                          # a deploy never writes through a link: it puts a file of its own there
    tree(install, {"stock.fst": b"changed data", "options.cfg": b"fov=120", "savegame/a.sav": b"a save", "logs/run.log": b"log", "mods/mine/mod.json": b"{}",
                   "data/textures/2.txm": b"generated", "cache/prop-mesh/x.pta": b"a bake", "mc2_base.exe": b"before", "crashes/x.dmp": b"dump", "empty/dir/f": b""})
    (install / "data/textures/1.txm").write_bytes(b"the game wrote here")
    (install / "system.cfg").unlink()
    assert not clean(place)
    place("lane-2")
    assert clean(place) and content(install) == new and content(place.seed) == seed_before
    assert not (install / "empty").exists() and not (install / "cache").exists()
    left = {p.relative_to(place.seed.parent / "_left/pc-lane-06").as_posix() for p in (place.seed.parent / "_left").rglob("*") if p.is_file()}
    assert left == {"options.cfg", "savegame/a.sav", "logs/run.log", "data/textures/2.txm", "empty/dir/f"}
    dumps = [p.name for p in place.crashes.rglob("*") if p.is_file()]
    assert sorted(dumps) == ["mc2.exe", "x.dmp"]                                               # a dump leaves with the exe it needs


@nt_only
def test_a_place_that_changes_hands_unused_writes_no_file_of_the_game(place, monkeypatch):
    wrote = []
    monkeypatch.setattr(si, "_swap_in", lambda make, target: wrote.append(target))
    place("lane-2")
    assert wrote == [] and si.read_state(place.path)["for"] == "lane-2"


@nt_only
def test_a_change_with_the_old_size_and_time_is_found(place):
    hidden_change(place.path / "data/textures/1.txm", b"transitioN")
    place("lane-2")
    assert (place.path / "data/textures/1.txm").read_bytes() == b"transition"


@nt_only
def test_a_refresh_that_was_killed_is_finished_by_the_next_and_no_game_starts_between(place, monkeypatch, capsys):
    install, real = place.path, si._swap_in
    dp.replace_file(tree(install, {"new.tmp": b"another build"}) / "new.tmp", install / "mc2.exe")
    (install / "data/textures/1.txm").write_bytes(b"the game wrote here")

    def killed(make, target):
        if target.name == "1.txm":
            raise KeyboardInterrupt
        real(make, target)
    monkeypatch.setattr(si, "_swap_in", killed)
    with pytest.raises(KeyboardInterrupt):
        place("lane-2")
    assert (install / si.MARKER).exists() and si.read_state(install)["for"] == "lane-1"
    with pytest.raises(SystemExit):
        gate.enforce(install, "a game")
    hidden = install / "SDL3.dll"                                                              # what the killed run did to it is unknown: no stamp counts now
    hidden_change(hidden, b"librarY")
    state = si.read_state(install)
    state["copies"]["SDL3.dll"] = place_stamp(hidden)
    (install / si.STATE).write_text(json.dumps(state), encoding="utf-8")
    monkeypatch.setattr(si, "_swap_in", real)
    place("lane-2")
    assert clean(place) and hidden.read_bytes() == b"library"


def place_stamp(path):
    import seed_parity
    return list(seed_parity._stamp(path))


@nt_only
def test_a_junction_goes_and_what_it_points_to_stays(place, tmp_path):
    outside = tree(tmp_path / "outside", {"keep.txt": b"keep"})
    subprocess.run(["cmd", "/c", "mklink", "/J", str(place.path / "mods_link"), str(outside)], check=True, capture_output=True, **console_child.child_kwargs(redirected=True))
    place("lane-2")
    assert not (place.path / "mods_link").exists() and (outside / "keep.txt").read_bytes() == b"keep"


@nt_only
def test_an_install_in_use_is_not_refreshed(place, monkeypatch):
    def held(folder, *_):
        raise deploy_lease.LeaseError("held by pid 1")
    monkeypatch.setattr(deploy_lease, "acquire_lease", held)
    with pytest.raises(SystemExit) as stop:
        place("lane-2")
    assert stop.value.code == 6 and si.read_state(place.path)["for"] == "lane-1"


@nt_only
def test_the_shared_mod_packs_stay_only_as_their_store_lists_them(place):
    install, store = place.path, place.seed.parent / "_compat-core/k1"
    tree(store, {"compat-core/data/tgl/a.tgl": b"model", "mc2x-compat/mod.json": b"{}", "mc2x-compat/a.csv": b"1"})
    listing = {p.relative_to(store).as_posix(): [p.stat().st_size, p.stat().st_mtime_ns] for p in store.rglob("*") if p.is_file()}
    (store / ".files.json").write_text(json.dumps(listing))
    (install / si.COMPAT_KEY).write_text("k1")
    for rel in listing:
        (install / "mods" / rel).parent.mkdir(parents=True, exist_ok=True)
        os.link(store / rel, install / "mods" / rel)
    place("lane-2")
    assert (install / "mods/compat-core/data/tgl/a.tgl").exists() and clean(place)
    dp.replace_file(tree(install, {"mods/n.tmp": b"{ credit }"}) / "mods/n.tmp", install / "mods/mc2x-compat/mod.json")
    tree(install, {"mods/compat-core/data/tgl/b.tgl": b"added by the lane"})
    place("lane-3")
    held = {p.relative_to(install / "mods").as_posix(): p.read_bytes() for p in (install / "mods").rglob("*") if p.is_file() and "core_unlocks" not in p.parts}
    assert held == {"compat-core/data/tgl/a.tgl": b"model", "mc2x-compat/mod.json": b"{}", "mc2x-compat/a.csv": b"1"} and clean(place)
    assert (store / "mc2x-compat/mod.json").read_bytes() == b"{}"


def test_a_deploy_that_skips_the_packs_keeps_their_source_times(tmp_path):
    """12-23: it wrote their rows without, so the refresh after it took 16,116 pack files for changed and removed them."""
    dp.write_manifest(str(tmp_path), {"mods/a": ("aa", 5, 111, 222), "mods/b": ("bb", 5, 111, 222)}, "s" * 40)
    hashes = {"mods/a": ("aa", 5, None, 222), "mods/b": ("bb", 5, None, 333), "new": ("cc", 1, None, 4)}
    dp.keep_source_times(hashes, str(tmp_path))
    assert hashes == {"mods/a": ("aa", 5, 111, 222), "mods/b": ("bb", 5, None, 333), "new": ("cc", 1, None, 4)}


@nt_only
def test_what_every_deploy_deletes_is_not_copied_first(place, iso, monkeypatch):  # noqa: F811
    """12-23: 1.23 GB of loose files that the pinned pak holds, copied into each new lane install and deleted by the deploy right after."""
    import pak_pin
    monkeypatch.setattr(pak_pin, "superseded", lambda src, digest: {"data/textures/1.txm": digest(Path(src) / "data/textures/1.txm"), "system.cfg": "another hash"})
    place("lane-2")
    assert not (place.path / "data/textures/1.txm").exists() and (place.path / "system.cfg").exists() and (place.seed / "data/textures/1.txm").exists()
    assert clean(place)


@pytest.fixture
def judged(monkeypatch, tmp_path):
    alarms = []
    monkeypatch.setattr(slot_lock, "alarm", lambda name, text, **k: alarms.append((name, text)))
    roots = (str(tmp_path / "mc2-seed"),)
    return lambda name, *trees: paths.new_install_refusal(tmp_path / "mc2-seed" / name, trees, roots), alarms


def test_only_the_two_names_of_a_place_are_new_lane_installs(judged, tmp_path):
    refusal, _ = judged
    slot, pool = "A:/Games/mc2-slot06", "D:/mc2-tmp/wt-pool-22"
    for name, tree_ in (("pc-lane-06", slot), ("pc-lane-06-b", slot), ("wt-pool-22", pool), ("wt-pool-22-b", pool), ("pc-lane-03", "A:/Games/mc2-maintools")):
        assert refusal(name, tree_) is None, name
    for name in ("surf-foam-moves-1222", "pc-lane-06-c", "pc-lane-07", "wt-pool-22", "mc2-slot06"):
        assert "keep-exe" in refusal(name, slot) and "/pc-lane-06," in refusal(name, slot), name
    for name in ("_lean-seed", "merge-standing-sim", "owner-test-x", "mod_smoke-stage", "x-abbefore"):     # seeds, the merge's, the owner's, pc_run's
        assert refusal(name, slot) is None, name
    assert refusal("mc2-maintools", "A:/Games/mc2-maintools") is None and refusal("my-item", "A:/Games/mc2-maintools")   # another tree: its folder's name
    clone = tree(tmp_path / "clone", {".git/HEAD": b"ref: refs/heads/claude/my-item\n"})                                # and its branch's, as pc_run picks it
    assert refusal("my-item", clone) is None and refusal("other-item", clone)


def test_an_ab_row_puts_the_before_build_into_the_second_install_of_the_place(tmp_path, monkeypatch):
    """An own install from before 12-23 too: its -abbefore was a new name. In the -b install itself both arms would be one build."""
    import io
    from types import SimpleNamespace
    seen = []
    monkeypatch.setattr(pc_run, "git", lambda *a: "a" * 40)
    monkeypatch.setattr(pc_run, "_ab_before", lambda ctx, log, wt, ainst, sha: seen.append(ainst.name) or 1)
    monkeypatch.setattr(pc_run, "_ab_cleanup", lambda *a: None)
    monkeypatch.setattr(pc_run, "ab_turn", lambda *a: contextlib.nullcontext())
    step = SimpleNamespace(row="ab:main", cmds=[])
    for install in ("pc-lane-06", "my-old-item", "pc-lane-06-b"):
        rc = pc_run._prep_ab(step, SimpleNamespace(repo="A:/Games/mc2-slot06", install=tmp_path / install, lock_wait=1), io.BytesIO())
        assert rc == (pc_run.RC_INFRA if install.endswith("-b") else 1)
    assert seen == ["pc-lane-06-b", "pc-lane-06-b"]


def test_the_clean_up_spares_both_installs_of_a_held_place(monkeypatch):
    import lane_slot
    monkeypatch.setattr(lane_slot, "running_lane_branches", lambda *a: set())
    held = [{"name": "x", "worktree": w} for w in ("D:/mc2-tmp/wt-pool-22", "A:/Games/mc2-slot06")]
    paths_ = lane_slot._protection(held)[2]
    for name in ("wt-pool-22", "wt-pool-22-b", "pc-lane-06", "pc-lane-06-b"):
        assert lane_slot.norm(f"{lane_slot.LANE_INSTALL_ROOT}/{name}") in paths_, name
    assert lane_slot.norm(f"{lane_slot.LANE_INSTALL_ROOT}/wt-pool-23") not in paths_


def test_another_folder_is_not_judged(tmp_path):
    assert paths.new_install_refusal(tmp_path / "release-check", ("A:/Games/mc2-slot06",), (str(tmp_path / "mc2-seed"),)) is None


@nt_only
def test_the_tool_refuses_a_lane_install_with_an_alarm_and_takes_a_named_exception(iso, homes, judged, monkeypatch):  # noqa: F811
    a, d = homes
    iso.main(["--copy-seed", "--from", str(a), "--to", str(d)])
    monkeypatch.setattr(paths, "LANE_INSTALL_ROOTS", (str(d.parent),))
    new = d.parent / "my-item-1223"
    with pytest.raises(SystemExit) as stop:
        iso.main(["--from", str(d), "--to", str(new)])
    assert stop.value.code == 7 and not new.exists() and judged[1][0][0] == "new_install_refused"
    assert iso.main(["--from", str(d), "--to", str(new), "--exception", "save test: untouched folder"]) == 0
    assert new.is_dir() and len(judged[1]) == 1


def test_a_deploy_of_another_branch_refreshes_first_and_the_same_branch_does_not(tmp_path):
    install = tree(tmp_path / "pc-lane-06", {".deployed_manifest.csv": b"m", si.STATE: json.dumps({"for": "claude/one", "copies": {}}).encode()})
    calls, codes, waits = [], [2, 0], []

    def run(argv, **_):
        calls.append(argv[-1])
        return subprocess.CompletedProcess(argv, codes.pop(0) if codes else 0)
    assert not si.hand_over(install, "claude/one", run=run) and calls == []
    assert si.hand_over(install, "claude/two", run=run, pause=waits.append)                   # the seed was being renewed the first time
    assert calls == ["claude/two"] * 2 and waits == [si.SEED_BUSY_S]
    (install / si.MARKER).write_text("{}")
    assert si.hand_over(install, "claude/one", run=run)                                       # half done: again, whoever asks
    own = tree(tmp_path / "owner-test-x", {".deployed_manifest.csv": b"m"})
    assert not si.hand_over(own, "claude/two", run=run)
    codes[:] = [5]
    with pytest.raises(SystemExit):
        si.hand_over(install, "claude/three", run=run)


def test_a_new_install_is_the_lanes_that_made_it(tmp_path):
    """Else the lane's second deploy took it for another lane's, and deleted the kept exe and moved the saves away."""
    install, asked = tree(tmp_path / "pc-lane-06", {".deployed_manifest.csv": b"m"}), []
    run = lambda argv, **_: asked.append(argv[-1]) or subprocess.CompletedProcess(argv, 0)  # noqa: E731
    si.finish(install, "", {"system.cfg": [1]})
    si.claim(install, "claude/one")
    assert si.read_state(install)["copies"] == {"system.cfg": [1]} and not si.hand_over(install, "claude/one", run=run) and asked == []
    assert si.hand_over(install, "", run=run) and asked == ["detached"]                         # a detached tree is another user
    si.claim(install, "")
    assert not si.hand_over(install, "", run=run) and si.hand_over(install, "claude/one", run=run)      # and so is the lane after it
    assert si.hand_over(install, "", run=run, force=True)


def test_the_claim_of_the_place_says_whose_the_install_is(tmp_path, registry):
    """Two detached studies one after the other are two users; one lane that checks out a commit, or deploys from another tree, is one."""
    install, asked = tree(tmp_path / "wt-pool-22-b", {".deployed_manifest.csv": b"m"}), []
    run = lambda argv, **_: asked.append(argv[-1]) or subprocess.CompletedProcess(argv, 0)  # noqa: E731
    registry({"D:/mc2-tmp/wt-pool-22": "study-one", "D:/mc2-tmp/wt-pool-23": "other"})
    si.claim(install, "")
    assert not si.hand_over(install, "", run=run) and not si.hand_over(install, "claude/any-branch", run=run)
    registry({"D:/mc2-tmp/wt-pool-22": "study-two"})
    assert si.hand_over(install, "", run=run) and asked == ["study-two"]
    (tmp_path / "registry.json").write_text("{", encoding="utf-8")
    assert not si.hand_over(install, "claude/x", run=run) and asked == ["study-two"]            # unreadable: nothing of a running lane goes


@nt_only
def test_make_isolated_names_the_owner_itself(iso, homes, monkeypatch, tmp_path, registry):  # noqa: F811
    a, d = homes
    monkeypatch.setattr(deploy_lease, "LEASE_REGISTRY_PATH", tmp_path / "leases.json")
    iso.main(["--copy-seed", "--from", str(a), "--to", str(d)])
    registry({"A:/Games/mc2-slot06": "claude/claimed"})
    for name, who in (("pc-lane-06", "claude/claimed"), ("pc-lane-07", dp.branch_of(Path.cwd()) or "detached")):
        assert iso.main(["--from", str(d), "--to", str(d.parent / name)]) == 0
        assert si.read_state(d.parent / name)["for"] == who


def test_an_old_pack_that_cannot_be_removed_stops_the_deploy(tmp_path, monkeypatch):
    install = tree(tmp_path / "mc2-seed/pc-lane-06", {"mods/compat-core/a": b"old", "art.fst": b"", "data/objects/object2.pak": b"", ".compat-key": b"old"})
    source = tree(tmp_path / "packs", {f"{m}/{f}": b"{}" for m in ("mc2x-compat", "mco-compat") for f in ("mod.json", "data/x")})
    monkeypatch.setenv("MC2_COMPAT_PACKS_DIR", str(source))
    monkeypatch.setattr(dp, "compat_store_root", lambda target: tmp_path / "store")
    monkeypatch.setattr(dp, "compat_key", lambda *a: "new")
    monkeypatch.setattr(dp.shutil, "rmtree", lambda *a, **k: None)
    with pytest.raises(SystemExit):
        dp.compat_core_payload(ROOT, str(install))


def test_the_before_build_of_an_ab_row_never_finds_what_the_lane_left_there(tmp_path, monkeypatch):
    """The before arm with the lane's own mods or an old bake would show no difference and prove nothing."""
    import io
    from types import SimpleNamespace
    (tmp_path / "wt/.git").mkdir(parents=True)
    install = tree(tmp_path / "pc-lane-06-b", {".deployed_manifest.csv": b"m", si.STATE: json.dumps({"for": "claude/one", "copies": {}}).encode()})
    asked = []
    monkeypatch.setattr(si.subprocess, "run", None)
    real = si.hand_over
    monkeypatch.setattr(si, "hand_over", lambda i, lane, say, force: asked.append(real(i, lane, say=say, force=force, run=lambda argv, **_: subprocess.CompletedProcess(argv, 5))))
    for name, value in (("git", lambda *a: ""), ("run_cmd", lambda *a: 0), ("branch_name", lambda repo: "claude/one")):
        monkeypatch.setattr(pc_run, name, value)
    monkeypatch.setattr(pc_run.console_child, "drop_links", lambda *a: None)
    log = io.BytesIO()
    assert pc_run._ab_before(SimpleNamespace(repo=tmp_path), log, tmp_path / "wt", install, "a" * 40) == pc_run.RC_INFRA
    assert b"refresh failed rc=5" in log.getvalue()                                            # it asked for the refresh, and no build without it


def test_a_before_and_an_after_exe_stand_in_one_install(tmp_path):
    install = tree(tmp_path / "pc-lane-06", {"mc2.exe": b"before"})
    kept = si.keep_exe(install, "base")
    dp.replace_file(tree(install, {"n.tmp": b"after"}) / "n.tmp", install / "mc2.exe")
    assert (kept.name, kept.read_bytes(), (install / "mc2.exe").read_bytes()) == ("mc2_base.exe", b"before", b"after")
    with pytest.raises(SystemExit):
        si.keep_exe(install, "../x")


def test_rows_run_in_the_install_of_the_place(tmp_path, monkeypatch):
    monkeypatch.setattr(pc_run, "lane_install_root", lambda *a: tmp_path)
    monkeypatch.setattr(pc_run, "LANE_INSTALL_ROOTS", (str(tmp_path),))
    assert pc_run.lane_install("my-item", "A:/Games/mc2-slot03") == tmp_path / "pc-lane-03"
    assert pc_run.lane_install("my-item", "D:/mc2-tmp/wt-pool-22") == tmp_path / "wt-pool-22"
    assert pc_run.lane_install("my-item", "A:/Games/mc2-maintools") == tmp_path / "my-item"
    tree(tmp_path / "my-item", {".deployed_manifest.csv": b"m"})                              # a lane that began before 12-23 keeps what it has
    assert pc_run.lane_install("my-item", "A:/Games/mc2-slot03") == tmp_path / "my-item"
