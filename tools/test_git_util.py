"""tools/_git_util.py against a throwaway repository (no network, no project state)."""
import os
import subprocess
import sys

import pytest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import _git_util as gu  # noqa: E402
import sys as _console_sys
from pathlib import Path as _ConsolePath
_console_sys.path.append(str(_ConsolePath(__file__).resolve().parents[1] / "scripts"))
import console_child  # noqa: E402

console_child = gu.console_child


def _run(root, *args):
    console_child.run_console(subprocess.run, ["git", "-C", str(root), "-c", "user.email=t@t", "-c", "user.name=t", *args], check=True,
                   capture_output=True)


@pytest.fixture()
def repo(tmp_path):
    _run(tmp_path, "init", "-q")
    _run(tmp_path, "config", "user.name", "t")
    _run(tmp_path, "config", "user.email", "t@t")
    (tmp_path / "a.txt").write_text("a\n")
    (tmp_path / "b.txt").write_text("b\n")
    _run(tmp_path, "add", "-A")
    _run(tmp_path, "commit", "-q", "-m", "init")
    return str(tmp_path)


def test_git_out_and_failure(repo):
    assert len(gu.git_out(repo, "rev-parse", "HEAD")) == 40
    with pytest.raises(gu.GitError):
        gu.git_out(repo, "rev-parse", "--verify", "no-such-ref")
    assert gu.is_repo(repo)


def test_status_entries_and_dirty_paths(repo):
    (open(os.path.join(repo, "a.txt"), "w")).write("changed\n")
    open(os.path.join(repo, "new.txt"), "w").write("n\n")
    entries = dict((p, xy) for xy, p in gu.status_entries(repo))
    assert entries["a.txt"].strip() == "M" and entries["new.txt"] == "??"
    assert gu.dirty_paths(repo) == {"a.txt", "new.txt"}
    assert gu.dirty_paths(repo, tracked_only=True) == {"a.txt"}


def test_rename_lists_both_paths(repo):
    _run(repo, "mv", "a.txt", "c.txt")
    paths = [p for _xy, p in gu.status_entries(repo)]
    assert "c.txt" in paths and "a.txt" in paths


def test_merge_in_progress_is_false_on_a_quiet_repo(repo):
    assert gu.merge_in_progress(repo) is False and gu.unmerged_paths(repo) == []


def test_commit_paths_commits_only_the_named_paths(repo):
    open(os.path.join(repo, "a.txt"), "w").write("changed\n")
    open(os.path.join(repo, "b.txt"), "w").write("changed\n")
    sha = gu.commit_paths(repo, ["a.txt"], "touch a", trailer="Co-Authored-By: T <t@t>")
    assert gu.git_out(repo, "rev-parse", "--short=9", "HEAD") == sha
    assert gu.git_out(repo, "show", "--name-only", "--format=", "HEAD").split() == ["a.txt"]
    assert "b.txt" in gu.dirty_paths(repo)


def test_commit_paths_refuses_when_something_else_is_staged(repo):
    open(os.path.join(repo, "a.txt"), "w").write("changed\n")
    open(os.path.join(repo, "b.txt"), "w").write("changed\n")
    _run(repo, "add", "b.txt")
    with pytest.raises(gu.GitError, match="swept in"):
        gu.commit_paths(repo, ["a.txt"], "touch a")
    assert gu.git_out(repo, "log", "--format=%s").splitlines() == ["init"]


# a2490b18a9 layout: Repin-Sim in the body, a blank line, then Co-Authored-By (git's trailer parser sees only the last paragraph)
A2490_MSG = ("OWNER-FB-1218 LRM: each missile rolls its own hit\n\n"
             "- salvo_roll.h: rollSalvo\n- fire sites: per-missile roll\n\n"
             "Repin-Sim: mc2_10,mc2_16,mc2_24 -- per-missile LRM hit roll (OWNERFB-18)\n\n"
             "Co-Authored-By: Claude Sonnet 5.5 <noreply@anthropic.com>\n")


def _commit_msg(repo, msg):
    _run(repo, "commit", "-q", "--allow-empty", "-m", msg)
    return gu.git_out(repo, "rev-parse", "HEAD")


def test_repin_line_outside_the_trailer_block_is_refused_loudly(repo):
    # git's own trailer parser misses this layout (the bug that made the re-pin select zero rows): refuse it, never read it as empty
    assert gu.git_out(repo, "log", "-1", "--format=%(trailers:key=Repin-Sim,valueonly)", _commit_msg(repo, A2490_MSG)) == ""
    with pytest.raises(gu.RepinDeclarationError, match="not in the final trailer paragraph"):
        gu.declared_repins(repo, "HEAD~1..HEAD")
    with pytest.raises(gu.RepinDeclarationError, match="not in the final trailer paragraph"):
        gu.commit_repins(repo, "HEAD")


# 702's 44736fbce5 layout: the Repin-Sim trailer alone, a blank line, then Co-Authored-By
F702_MSG = ("terrobj.cpp: restore CRLF line endings; declare sim repin\n\n"
            "Repin-Sim: mc2_10 -- fence segment footprint (OWNERFB-09)\n\n"
            "Co-Authored-By: Claude Sonnet 5.5 <noreply@anthropic.com>\n")
MIXED_MSG = "x\n\nRepin-Sim: mc2_10 -- why\nnot a trailer line\nCo-Authored-By: a <b@c>\n"


@pytest.mark.parametrize("msg", [F702_MSG, MIXED_MSG, "Repin-Sim: mc2_10 -- subject line\n",
                                 "x\n\nRepin-Sim: mc2_10 -- why\n", "x\n\nRepin-Sim: mc2_10 -- why\nCo-Authored-By: a <b@c>\n"])
def test_parser_agrees_with_git_trailers_or_refuses(repo, msg):
    sha = _commit_msg(repo, msg)
    git_sees = gu.git_out(repo, "log", "-1", "--format=%(trailers:key=Repin-Sim,valueonly)", sha).strip()
    try:
        ours = gu.commit_repins(repo, sha)
    except gu.RepinDeclarationError:
        assert msg in (F702_MSG, MIXED_MSG, "Repin-Sim: mc2_10 -- subject line\n")   # refused: never a silent empty set
        return
    assert git_sees.startswith("mc2_10") and ours == {"mc2_10"}


def test_repin_trailer_block_still_declared(repo):
    _commit_msg(repo, "x\n\nRepin-Sim: mc2_10 -- why\nCo-Authored-By: a <b@c>\n")
    _commit_msg(repo, "y\n\nrepin-sim: mc2_01 -- lower-case key\n")
    assert gu.declared_repins(repo, "HEAD~2..HEAD") == {"mc2_01", "mc2_10"}


def test_repin_line_naming_no_mission_fails_loudly(repo):
    _commit_msg(repo, "x\n\nRepin-Sim:  -- forgot the mission\n\nCo-Authored-By: a <b@c>\n")
    with pytest.raises(gu.RepinDeclarationError, match="names no mission"):
        gu.declared_repins(repo, "HEAD~1..HEAD")
    with pytest.raises(gu.RepinDeclarationError):
        gu.parse_repin_message("Repin-Sim\n")


def test_prose_mentions_are_not_declarations():
    assert gu.parse_repin_message("fix the Repin-Sim parser\n- Repin-Sim lines anywhere\n") == set()


def test_repin_stale_declared_range_with_a2490_layout_refuses(repo, monkeypatch, capsys):
    import repin_stale
    _commit_msg(repo, A2490_MSG)
    monkeypatch.setattr(repin_stale, "ROOT", repo)
    monkeypatch.setattr(repin_stale, "scan", lambda: (_ for _ in ()).throw(AssertionError("must refuse before scanning")))
    assert repin_stale.main(["--declared", "HEAD~1..HEAD", "--only", "mc2_10"]) == 2
    assert "not in the final trailer paragraph" in capsys.readouterr().out
    _commit_msg(repo, "fixed\n\nRepin-Sim: mc2_10 -- why\nCo-Authored-By: a <b@c>\n")
    monkeypatch.setattr(repin_stale, "scan", lambda: [])
    assert repin_stale.main(["--declared", "HEAD~1..HEAD", "--only", "mc2_10"]) == 0


def test_repin_stale_declared_range_declaring_nothing_refuses(repo, monkeypatch, capsys):
    import repin_stale
    _commit_msg(repo, "no declaration here\n\nCo-Authored-By: a <b@c>\n")
    monkeypatch.setattr(repin_stale, "ROOT", repo)
    monkeypatch.setattr(repin_stale, "scan", lambda: (_ for _ in ()).throw(AssertionError("must refuse before scanning")))
    assert repin_stale.main(["--declared", "HEAD~1..HEAD"]) == 2
    assert "no Repin-Sim declaration" in capsys.readouterr().out
    _commit_msg(repo, "bad\n\nRepin-Sim: -- no mission\n")
    assert repin_stale.main(["--declared", "HEAD~1..HEAD"]) == 2
    assert "names no mission" in capsys.readouterr().out


def test_main_red_alarm_flags_repin_lines_outside_the_trailer_block(repo):
    import main_red_alarm
    base = gu.git_out(repo, "rev-parse", "HEAD")
    pin = os.path.join(repo, "tests", "smoke", "sim_determinism")
    os.makedirs(pin)
    for m in ("mc2_10", "mc2_16", "mc2_24"):
        open(os.path.join(pin, m + ".json"), "w").write("{}\n")
    _run(repo, "add", "-A")
    _commit_msg(repo, A2490_MSG)
    assert any("malformed" in p and "final trailer paragraph" in p for p in main_red_alarm.undeclared_repins(repo, base, "HEAD"))
    good = gu.git_out(repo, "rev-parse", "HEAD")
    open(os.path.join(pin, "mc2_16.json"), "w").write("{ }\n")
    _run(repo, "add", "-A")
    _commit_msg(repo, "ok\n\nRepin-Sim: mc2_16 -- why\nCo-Authored-By: a <b@c>\n")
    assert main_red_alarm.undeclared_repins(repo, good, "HEAD") == []
    open(os.path.join(pin, "mc2_10.json"), "w").write("{ }\n")
    _run(repo, "add", "-A")
    _commit_msg(repo, "bad\n\nRepin-Sim: -- no mission\n")
    assert any("malformed" in p for p in main_red_alarm.undeclared_repins(repo, base, "HEAD"))
