"""The install stamp of launch queue slice 2, and the queue's off switch and history file. No game, no live lease, no live ops folder."""
import collections
import json
import os

import pytest

from scripts import deploy_coherence_gate
from scripts.smoke_lib import install_seal, launch_queue


@pytest.fixture()
def install(tmp_path):
    root = tmp_path / "install"
    for rel, text in {"mc2.exe": "exe", "options.cfg": "ResolutionX = 854", ".deploy-inputs.json": "{}", "data/missions/a.fit": "a",
                      "shaders_vk/b.spv": "b", "mods/m/mod.json": "{}", "mods/m/data/extra.fit": "not in the manifest"}.items():
        (root / rel).parent.mkdir(parents=True, exist_ok=True)
        (root / rel).write_text(text, encoding="utf-8")
    rows = ["manifest_version,v1", "relpath,src_path,sha256,src_commit"]
    rows += [f"{rel},x,00,abcdef0" for rel in ("mc2.exe", "data\\missions\\A.fit", "shaders_vk/b.spv", "mods/m/mod.json")]
    (root / ".deployed_manifest.csv").write_text("\n".join(rows) + "\n", encoding="utf-8")
    return root


def test_the_same_install_has_the_same_stamp(install):
    first, again = install_seal.take(install), install_seal.take(install)
    assert install_seal.same(first, again) and install_seal.seal_id(first) == install_seal.seal_id(again)
    assert "data/missions/a.fit" in first["files"] and "missing" not in first["files"].values()   # the manifest's case and slashes do not matter


@pytest.mark.parametrize("rel", ["mc2.exe", ".deployed_manifest.csv", ".deploy-inputs.json", "options.cfg", "data/missions/a.fit", "shaders_vk/b.spv",
                                 "mods/m/mod.json", "mods/m/data/extra.fit", "mods/m/data/new.fit", "mods/other/new.fit", "prefs.cfg", "system.cfg", "art.fst",
                                 "data/loose.fit", "data/art/new.tga", "data/textures/new.tga"])
def test_a_changed_or_new_file_is_noticed_and_named(install, rel):
    before = install_seal.take(install)
    (install / rel).parent.mkdir(parents=True, exist_ok=True)
    (install / rel).write_text("something else", encoding="utf-8")
    after = install_seal.take(install)
    assert not install_seal.same(before, after) and rel in install_seal.changes(before, after)


@pytest.mark.parametrize("rel", ["mc2.exe", "options.cfg", "data/missions/a.fit", "mods/m/data/extra.fit"])
def test_a_deleted_file_is_noticed(install, rel):
    before = install_seal.take(install)
    (install / rel).unlink()
    assert rel in install_seal.changes(before, install_seal.take(install))


def test_a_rewritten_file_of_the_same_size_is_noticed_by_its_time(install):
    before = install_seal.take(install)
    path = install / "data/missions/a.fit"
    path.write_text("b", encoding="utf-8")
    os.utime(path, ns=(1, 1))
    assert install_seal.changes(before, install_seal.take(install)) == ["data/missions/a.fit"]


@pytest.mark.parametrize("rel", ["cache/x", "debug_state/x", "crashes/x", "savegame/x", "logs/x", "mods/.modindex-cache", "mods/m/.modindex-cache",
                                 "mods/.campaign-auto.json", "mods/m/savegame/x", "mods/m/cache/x", "ring_trace.log", ".preflight_cache.json",
                                 "data/textures/a.txm", "data/textures/a.lst", "data/tgl/a/b.cookstamp", "imgui.ini", "launcher_env.json"])
def test_what_a_run_writes_is_left_out(install, rel):
    before = install_seal.take(install)
    (install / rel).parent.mkdir(parents=True, exist_ok=True)
    (install / rel).write_text("written by a run", encoding="utf-8")
    assert install_seal.same(before, install_seal.take(install))


def test_a_mod_folder_named_cache_deeper_down_still_counts(install):
    before = install_seal.take(install)
    (install / "mods/m/data/cache").mkdir()
    (install / "mods/m/data/cache/x.fit").write_text("x", encoding="utf-8")
    assert not install_seal.same(before, install_seal.take(install))


def test_a_cooked_file_that_the_deploy_listed_still_counts(install):
    with open(install / ".deployed_manifest.csv", "a", encoding="utf-8") as f:
        f.write("data/textures/a.txm,x,00,abcdef0\n")
    before = install_seal.take(install)
    (install / "data/textures").mkdir()
    (install / "data/textures/a.txm").write_text("x", encoding="utf-8")
    assert install_seal.changes(before, install_seal.take(install)) == ["data/textures/a.txm"]


def test_the_settings_a_run_writes_itself_are_not_a_foreign_change(install):
    before = install_seal.take(install)
    (install / "prefs.cfg").write_text("the game writes a missing one", encoding="utf-8")
    assert install_seal.foreign_changes(before, install_seal.take(install)) == []
    (install / "options.cfg").write_text("saved on the options page", encoding="utf-8")
    after = install_seal.take(install)
    assert install_seal.foreign_changes(before, after) == ["options.cfg"] and install_seal.foreign_changes(before, after, menus=True) == []
    assert install_seal.foreign_changes(before, None, menus=True) == ["the stamp could not be taken"]


def test_a_deploy_in_progress_changes_the_stamp(install):
    assert install_seal.MARKER == deploy_coherence_gate.MARKER_NAME
    before = install_seal.take(install)
    deploy_coherence_gate.write_marker(install, "deploying")
    assert install_seal.changes(before, install_seal.take(install)) == ["a deploy started or ended"]


def test_a_stamp_that_failed_equals_nothing(install, monkeypatch):
    good = install_seal.take(install)

    def denied(*_a):
        raise PermissionError(13, "denied")
    monkeypatch.setattr(install_seal, "_listing", denied)
    monkeypatch.setattr(install_seal.time, "sleep", lambda s: None)
    assert install_seal.take(install) is None
    assert not install_seal.same(None, None) and not install_seal.same(good, None)
    assert install_seal.changes(good, None) == ["the stamp could not be taken"]


def test_a_file_that_is_busy_for_a_moment_does_not_spoil_the_stamp(install, monkeypatch):
    good, tries, real = install_seal.take(install), [], install_seal._sha256

    def busy_once(path):
        tries.append(path)
        if len(tries) == 1:
            raise PermissionError(13, "in use by a virus scanner")
        return real(path)
    monkeypatch.setattr(install_seal, "_sha256", busy_once)
    monkeypatch.setattr(install_seal.time, "sleep", lambda s: None)
    assert install_seal.same(good, install_seal.take(install))


Usage = collections.namedtuple("Usage", "total used free")


def test_a_nearly_full_disk_is_refused_in_words_the_merge_tools_read(tmp_path):
    import merge_gate
    said = install_seal.disk_refusal([tmp_path / "not" / "there" / "yet"], usage=lambda p: Usage(1, 1, 2**30))
    assert "1.0 GB free" in said and merge_gate.infra_status(9, said)
    assert install_seal.disk_refusal([tmp_path], usage=lambda p: Usage(1, 1, 50 * 2**30)) == ""

    def unreadable(_p):
        raise OSError("no such drive")
    assert install_seal.disk_refusal([tmp_path], usage=unreadable) == ""


@pytest.fixture()
def ops(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_OPS_DIR", str(tmp_path / "ops"))
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "card.json"))
    monkeypatch.setattr(launch_queue, "_warned", False)
    (tmp_path / "ops").mkdir()
    return tmp_path / "ops"


@pytest.mark.parametrize("text,checks,history", [(None, True, True), ("", False, False), ("checks", False, True), ("CHECKS\nhistory", False, False),
                                                 ("off since 02:00, broken", False, False), ("history", True, False)])
def test_the_off_file(ops, text, checks, history):
    if text is not None:
        (ops / "LAUNCH-QUEUE-OFF").write_text(text, encoding="utf-8")
    assert (launch_queue.part_on("checks"), launch_queue.part_on("history")) == (checks, history)


def test_an_off_file_that_cannot_be_read_turns_everything_off(ops):
    (ops / "LAUNCH-QUEUE-OFF").mkdir()
    assert not launch_queue.part_on("checks")


def _rows(ops):
    return [json.loads(line) for line in (ops / "state/launch-history.jsonl").read_text(encoding="utf-8").splitlines()]


def test_a_row_is_written_once_and_a_run_without_an_ending_is_unclear(ops, monkeypatch):
    at_exit = []
    monkeypatch.setattr(launch_queue.atexit, "register", lambda f, *a: at_exit.append((f, a)))
    done, lost = launch_queue.Launch(tool="run_smoke"), launch_queue.Launch(tool="run_smoke")
    done.end("PASS")
    for f, a in at_exit:
        f(*a)
    assert [r["outcome"] for r in _rows(ops)] == ["PASS", "UNCLEAR"]
    assert all(set(r) == set(launch_queue.FIELDS) and r["granted"] is None for r in _rows(ops)) and lost.open is False


@pytest.mark.parametrize("env,expected", [({}, "check"), ({"MC2_IN_GATE": "1"}, "merge"), ({"MC2_BOX_MERGE": "1"}, "merge"),
                                          ({"MC2_GAME_CLASS": "timing", "MC2_BOX_MERGE": "1"}, "timing")])
def test_the_class_of_a_run(ops, monkeypatch, env, expected):
    monkeypatch.setattr(launch_queue.atexit, "register", lambda *a: None)
    for name in ("MC2_IN_GATE", "MC2_BOX_MERGE", "MC2_GAME_CLASS"):
        monkeypatch.delenv(name, raising=False)
    for name, value in env.items():
        monkeypatch.setenv(name, value)
    assert launch_queue.Launch().row["class"] == expected


def test_a_history_that_cannot_be_written_warns_once_and_stops_nothing(ops, capsys):
    (ops / "state").write_text("a file where the folder should be", encoding="utf-8")
    launch_queue.record({"outcome": "PASS"})
    launch_queue.record({"outcome": "PASS"})
    assert capsys.readouterr().err.count("was not written") == 1


def test_a_full_history_starts_a_new_file(ops, monkeypatch):
    launch_queue.record({"outcome": "PASS"})
    monkeypatch.setattr(launch_queue, "HISTORY_MAX", 10)
    launch_queue.record({"outcome": "FAIL"})
    assert [r["outcome"] for r in _rows(ops)] == ["FAIL"] and len(list((ops / "state").glob("launch-history-*.jsonl"))) == 1


def test_a_test_without_its_own_ops_folder_never_writes_the_live_history(tmp_path, monkeypatch):
    monkeypatch.delenv("MC2_OPS_DIR", raising=False)
    monkeypatch.setenv("MC2_HOST_LEASE_PATH", str(tmp_path / "card.json"))
    monkeypatch.setattr(launch_queue, "part_on", lambda part: True)
    monkeypatch.setattr(launch_queue, "ops_dir", lambda: pytest.fail("the live ops folder was asked for"))
    launch_queue.record({"outcome": "PASS"})


# ---- one install check for a list of runs (tools/pc_run.py CardGroup, 12-22)

@pytest.fixture
def checks(install, tmp_path, monkeypatch):
    """run_smoke._check_before_queue on `install`; .ran counts the real checks, .exit makes them refuse."""
    import types
    from scripts import run_smoke
    c = types.SimpleNamespace(ran=0, exit=None, head="a" * 40)
    args = types.SimpleNamespace(exe=str(install / "mc2.exe"), verify_preflight=False, strict=False, guard=False, guard_fatal=False,
                                 skip_preflight_cache=False, menu_canary=False, play_campaign=None, menu_shot=None, via_menu=False)

    def check(_):
        c.ran += 1
        if c.exit:
            raise SystemExit(c.exit)
    monkeypatch.setattr(run_smoke, "_check_install", check)
    monkeypatch.setattr(run_smoke, "_check_staleness", lambda a: None)
    monkeypatch.setattr(run_smoke, "_report_asset_parity", lambda a: None)
    monkeypatch.setattr(run_smoke.console_child, "run_console", lambda *a, **k: types.SimpleNamespace(returncode=0, stdout=c.head + "\n"))
    monkeypatch.setenv(install_seal.CHECKED_ENV, str(tmp_path / "checked.json"))
    c.args, c.run = args, lambda: run_smoke._check_before_queue(args, None)
    return c


def test_the_second_run_of_a_list_does_not_check_the_same_install_again(checks, install, capsys):
    assert checks.run() == checks.run() == install_seal.take(install) and checks.ran == 1
    assert "not checked twice" in capsys.readouterr().err


@pytest.mark.parametrize("what", ["file", "head", "switch", "damaged", "no list"])
def test_a_shared_check_holds_only_for_the_same_install_commit_and_switches(checks, install, tmp_path, monkeypatch, what):
    checks.run()
    if what == "file":
        (install / "options.cfg").write_text("changed")
    elif what == "head":
        checks.head = "b" * 40
    elif what == "switch":
        checks.args.guard_fatal = True
    elif what == "damaged":
        (tmp_path / "checked.json").write_text("{")
    else:
        monkeypatch.delenv(install_seal.CHECKED_ENV)
    checks.run()
    assert checks.ran == 2


def test_a_check_that_refused_is_never_shared(checks):
    checks.exit = 2
    for _ in range(2):
        with pytest.raises(SystemExit):
            checks.run()
    assert checks.ran == 2
