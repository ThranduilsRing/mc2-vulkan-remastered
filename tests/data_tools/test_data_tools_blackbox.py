"""Black-box pins for data_tools/pak and data_tools/aseconv (INFRA-06.2 S8).

The checks use only the command line, the input files and the files/console the
tools produce, so the same file runs GREEN on the original and the rewritten tool.

  MC2_DATATOOLS_DIR   directory holding pak.exe / aseconv.exe (default: build64-ninja/out/data_tools)
  MC2_DATATOOLS_BASELINE_DIR   optional second directory; outputs must match it byte for byte
"""
import hashlib
import os
import subprocess
import sys
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "scripts"))
import console_child  # noqa: E402
EXE = ".exe" if sys.platform == "win32" else ""

TOOLS = Path(os.environ.get("MC2_DATATOOLS_DIR") or REPO / "build64-ninja" / "out" / "data_tools")
BASELINE = os.environ.get("MC2_DATATOOLS_BASELINE_DIR")

pytestmark = pytest.mark.skipif(not (TOOLS / ("pak" + EXE)).exists(), reason="data_tools not built")


def run(tool_dir, name, args, cwd):
    return subprocess.run([str(Path(tool_dir) / (name + EXE)), *args], cwd=cwd, capture_output=True, timeout=120,
                          **console_child.child_kwargs(redirected=True))


def tool_dirs():
    dirs = [TOOLS]
    if BASELINE:
        dirs.append(Path(BASELINE))
    return dirs


# ---------------------------------------------------------------------------
# pak
# ---------------------------------------------------------------------------

RSP = b"a.txt\r\n<NULL>\r\nb.bin\r\nmissing.x\r\n\r\nempty.dat\r\nSub\\A.TXT  \r\n"


def make_pak_inputs(root):
    root.mkdir(parents=True, exist_ok=True)
    (root / "a.txt").write_bytes(b"hello world\n")
    (root / "b.bin").write_bytes(bytes((i * 37 + 11) & 0xFF for i in range(10000)))
    (root / "empty.dat").write_bytes(b"")
    (root / "sub").mkdir(exist_ok=True)
    (root / "sub" / "a.txt").write_bytes(b"hello world\n")
    (root / "l.rsp").write_bytes(RSP)


def unpacked_sizes(directory):
    return {p.name: p.stat().st_size for p in sorted(directory.iterdir())}


@pytest.mark.parametrize("tool_dir", tool_dirs(), ids=lambda p: Path(p).name)
def test_pak_pack_unpack_contract(tool_dir, tmp_path):
    make_pak_inputs(tmp_path)
    assert run(tool_dir, "pak", ["-f", "out.pak", "-r", "l.rsp"], tmp_path).returncode == 0
    assert (tmp_path / "out.pak").stat().st_size > 0
    assert run(tool_dir, "pak", ["-d", "-f", "out.pak", "-p", "un"], tmp_path).returncode == 0
    un = tmp_path / "un"
    # six non-blank rsp lines -> six packets, numbered from 0
    assert sorted(p.name for p in un.iterdir()) == [f"packet_{n}" for n in range(6)]
    assert (un / "packet_0").read_bytes() == b"hello world\n"
    assert (un / "packet_2").read_bytes() == (tmp_path / "b.bin").read_bytes()
    assert (un / "packet_4").read_bytes() == b""
    # a path written with a backslash and mixed case resolves to the lower-case file
    assert (un / "packet_5").read_bytes() == b"hello world\n"


def test_pak_outputs_match_baseline(tmp_path):
    if not BASELINE:
        pytest.skip("no baseline dir")
    digests = []
    sizes = []
    for index, tool_dir in enumerate(tool_dirs()):
        work = tmp_path / f"w{index}"
        make_pak_inputs(work)
        run(tool_dir, "pak", ["-f", "out.pak", "-r", "l.rsp"], work)
        run(tool_dir, "pak", ["-d", "-f", "out.pak", "-p", "un"], work)
        digests.append(hashlib.sha256((work / "out.pak").read_bytes()).hexdigest())
        sizes.append(unpacked_sizes(work / "un"))
    assert digests[0] == digests[1]
    assert sizes[0] == sizes[1]


@pytest.mark.parametrize("tool_dir", tool_dirs(), ids=lambda p: Path(p).name)
def test_pak_usage_and_missing_args(tool_dir, tmp_path):
    no_args = run(tool_dir, "pak", [], tmp_path)
    assert no_args.returncode == 1
    assert b"[-d] [-c] <-f pak_file> [-r rsp_file] [-p path]" in no_args.stdout
    assert run(tool_dir, "pak", ["-r", "x.rsp"], tmp_path).returncode == 1
    assert run(tool_dir, "pak", ["-f", "x.pak"], tmp_path).returncode == 1


# ---------------------------------------------------------------------------
# aseconv: console transcript and exit code on inputs the loader rejects
# ---------------------------------------------------------------------------

INI_SCENARIOS = {
    "plain.ini": '[TGLData]\nst FileName="foo"\nst ShadowName="bar"\n\n[TGLDamage]\nst FileName="foodam"\nst ShadowName="bardam"\n',
    "lod.ini": '[TGLData]\nst FileName0="lodzero"\nst FileName1="lodone"\nst ShadowName="lodshadow"\n',
    "anim.ini": '[TGLData]\nst FileName="body"\n\n[Animation:0]\nst AnimationName="walk"\n\n[Animation:1]\nst AnimationName="run"\n',
    "mech.ini": '[TGLData]\nst FileName="Madcat"\nst ShadowName="MadcatX"\n\n[Gestures0]\nl Dummy=1\n',
    "empty.ini": "",
}


def make_ase_inputs(root):
    root.mkdir(parents=True, exist_ok=True)
    for name, body in INI_SCENARIOS.items():
        text = "FITini\n\n" + body + "\nFITend\n" if body else "FITini\nFITend\n"
        (root / name).write_bytes(text.encode())
    (root / "a_dir.ini").mkdir(exist_ok=True)
    (root / "list.txt").write_bytes(b"plain.ini\n\nlod.ini\n")


def transcript(result):
    lines = result.stdout.decode(errors="replace").replace("\r\n", "\n").splitlines()
    return [ln for ln in lines if ln.startswith("Processing ")]


SCENARIOS = {
    "file_plain": ["-file", "plain.ini", "-dst-path", "out"],
    "file_lod": ["-file", "lod.ini", "-dst-path", "out"],
    "file_anim": ["-file", "anim.ini", "-dst-path", "out"],
    "file_mech": ["-file", "mech.ini", "-dst-path", "out"],
    "file_empty": ["-file", "empty.ini", "-dst-path", "out"],
    "file_missing": ["-file", "nothere.ini"],
    "prefix_scan": ["-prefix-path", "./", "-dst-path", "out"],
    "list_file": ["-prefix-path", "./", "-list", "list.txt", "-dst-path", "out"],
    "quoted_dst": ["-file", "plain.ini", "-dst-path", '"out dir"'],
    "flags_case": ["-FILE", "plain.ini", "-Dst-Path", "out", "-arm"],
}


def run_scenario(tool_dir, work, args):
    result = run(tool_dir, "aseconv", args, work)
    outputs = sorted(str(p.relative_to(work)) for p in work.rglob("*")
                     if p.is_file() and p.suffix.lower() in (".tgl", ".agl", ".arm"))
    return result.returncode, transcript(result), outputs


@pytest.mark.parametrize("tool_dir", tool_dirs(), ids=lambda p: Path(p).name)
def test_aseconv_usage(tool_dir, tmp_path):
    result = run(tool_dir, "aseconv", [], tmp_path)
    assert result.returncode == 1
    assert b"<-file file.ase | -prefix-path /path/to/ase/files/>" in result.stdout


@pytest.mark.parametrize("tool_dir", tool_dirs(), ids=lambda p: Path(p).name)
def test_aseconv_plain_transcript(tool_dir, tmp_path):
    make_ase_inputs(tmp_path)
    code, lines, _ = run_scenario(tool_dir, tmp_path, SCENARIOS["file_plain"])
    assert code == 0
    assert lines == [
        "Processing Main Shape foo.ase",
        "Processing Shadow Shape bar.ase",
        "Processing Damage Shape foodam.ase",
        "Processing Damage Shadow Shape bardam.ase",
    ]


@pytest.mark.parametrize("tool_dir", tool_dirs(), ids=lambda p: Path(p).name)
def test_aseconv_lod_transcript(tool_dir, tmp_path):
    make_ase_inputs(tmp_path)
    _, lines, _ = run_scenario(tool_dir, tmp_path, SCENARIOS["file_lod"])
    assert lines == [
        "Processing Main Shape lodzero.ase",
        "Processing Main Shape lodone.ase",
        "Processing Main Shape lodone.ase",
        "Processing Shadow Shape lodshadow.ase",
    ]


@pytest.mark.parametrize("tool_dir", tool_dirs(), ids=lambda p: Path(p).name)
def test_aseconv_anim_transcript(tool_dir, tmp_path):
    make_ase_inputs(tmp_path)
    _, lines, _ = run_scenario(tool_dir, tmp_path, SCENARIOS["file_anim"])
    assert lines[0] == "Processing Main Shape body.ase"
    assert [ln for ln in lines[1:] if ln.startswith("Processing Animation")] == [
        "Processing Animation walk.ase",
        "Processing Animation run.ase",
    ]


def test_aseconv_scenarios_match_baseline(tmp_path):
    if not BASELINE:
        pytest.skip("no baseline dir")
    results = []
    for index, tool_dir in enumerate(tool_dirs()):
        work = tmp_path / f"w{index}"
        make_ase_inputs(work)
        results.append({name: run_scenario(tool_dir, work, args) for name, args in SCENARIOS.items()})
    for name in SCENARIOS:
        assert results[0][name] == results[1][name], name
