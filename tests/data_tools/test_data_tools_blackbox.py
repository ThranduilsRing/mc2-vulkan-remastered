"""Black-box pins for data_tools/pak, makefst, aseconv and makersp, and the string library in res/ (INFRA-06.2 S8, S25).

The checks use only the command line, the input files and the files/console the
tools produce, so the same file runs GREEN on the original and the rewritten tool.

  MC2_DATATOOLS_DIR   directory holding pak.exe / makefst.exe / aseconv.exe / makersp.exe (default: build64-ninja/out/data_tools);
                      the string library is taken from its sibling res/
  MC2_DATATOOLS_BASELINE_DIR   optional second directory; outputs must match it byte for byte
"""
import ctypes
import hashlib
import os
import re
import subprocess
import sys
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "scripts"))
import console_child  # noqa: E402
EXE = ".exe" if sys.platform == "win32" else ""

FAILED_EXIT = (-1, 255, 0xFFFFFFFF)   # main() returning -1: the shell and Windows report it differently
TOOLS = Path(os.environ.get("MC2_DATATOOLS_DIR") or REPO / "build64-ninja" / "out" / "data_tools")
BASELINE = os.environ.get("MC2_DATATOOLS_BASELINE_DIR")

TOOL_NAMES = ("pak", "makefst", "aseconv", "makersp")


def skip_reason(name, tools=TOOLS, explicit="MC2_DATATOOLS_DIR" in os.environ, repo=REPO, built=None, source=None):
    """Why the tests of one tool cannot run here, or None.

    A normal build does not make the data tools, so a tree may hold none, some, or programs built from older
    source: those skip. A folder named by MC2_DATATOOLS_DIR must hold every tool, current: it never skips.
    `built` and `source` name another program and its source (the string library) instead of a data tool.
    """
    if explicit:
        return None
    exe = Path(built) if built else Path(tools) / (name + EXE)
    if not exe.exists():
        return f"{name} not built"
    if exe.stat().st_mtime < (Path(repo) / (source or f"data_tools/{name}.cpp")).stat().st_mtime:
        return f"{name} older than its source"
    return None


@pytest.fixture(autouse=True)
def _tool_is_current(request):
    tool = request.node.name.split("_")[1]
    if tool in TOOL_NAMES:
        reason = skip_reason(tool)
        if reason:
            pytest.skip(reason)


def test_skip_reason_missing_old_and_named_folder(tmp_path):
    repo, tools = tmp_path / "repo", tmp_path / "tools"
    (repo / "data_tools").mkdir(parents=True)
    tools.mkdir()
    source, exe = repo / "data_tools" / "pak.cpp", tools / ("pak" + EXE)
    source.write_text("// source\n")
    assert skip_reason("pak", tools, False, repo) == "pak not built"
    assert skip_reason("pak", tools, True, repo) is None
    exe.write_bytes(b"exe")
    os.utime(source, (2_000_000_000, 2_000_000_000))
    os.utime(exe, (1_900_000_000, 1_900_000_000))
    assert skip_reason("pak", tools, False, repo) == "pak older than its source"
    assert skip_reason("pak", tools, True, repo) is None
    os.utime(exe, (2_100_000_000, 2_100_000_000))
    assert skip_reason("pak", tools, False, repo) is None


def test_skip_reason_string_library_and_makersp(tmp_path):
    (tmp_path / "res" / "res_conv").mkdir(parents=True)
    source, library = tmp_path / "res" / "res_conv" / "strings.res.cpp", tmp_path / "mc2res"
    source.write_text("// table\n")
    args = dict(explicit=False, repo=tmp_path, built=library, source=STRINGS_SOURCE)
    assert skip_reason("string library", **args) == "string library not built"
    library.write_bytes(b"dll")
    os.utime(source, (2_000_000_000, 2_000_000_000))
    os.utime(library, (1_900_000_000, 1_900_000_000))
    assert skip_reason("string library", **args) == "string library older than its source"
    os.utime(library, (2_100_000_000, 2_100_000_000))
    assert skip_reason("string library", **args) is None
    assert "makersp" in TOOL_NAMES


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
# pak: option parsing and packet edge cases (INFRA-06.2 S25)
# ---------------------------------------------------------------------------

@pytest.mark.parametrize("tool_dir", tool_dirs(), ids=lambda p: Path(p).name)
def test_pak_unknown_options_and_dangling_value(tool_dir, tmp_path):
    make_pak_inputs(tmp_path)
    # an unknown flag is ignored; a value flag with no value is ignored too
    assert run(tool_dir, "pak", ["-z", "-f", "u.pak", "-r", "l.rsp", "-p"], tmp_path).returncode == 0
    assert (tmp_path / "u.pak").stat().st_size > 0
    # -d needs no rsp file
    assert run(tool_dir, "pak", ["-d", "-f", "u.pak"], tmp_path).returncode == 0
    assert (tmp_path / "packet_0").read_bytes() == b"hello world\n"


@pytest.mark.parametrize("tool_dir", tool_dirs(), ids=lambda p: Path(p).name)
def test_pak_rsp_in_subdirectory_is_relative_to_rsp(tool_dir, tmp_path):
    root = tmp_path / "res"
    root.mkdir()
    (root / "x.txt").write_bytes(b"xx")
    (root / "l.rsp").write_bytes(b"X.TXT\n<NULL>trailing\nnone.bin\n")
    assert run(tool_dir, "pak", ["-f", "o.pak", "-r", "res/l.rsp"], tmp_path).returncode == 0
    assert run(tool_dir, "pak", ["-d", "-f", "o.pak", "-p", "un"], tmp_path).returncode == 0
    un = tmp_path / "un"
    assert [(p.name, p.stat().st_size) for p in sorted(un.iterdir())] == [
        ("packet_0", 2), ("packet_1", 0), ("packet_2", 0)]


@pytest.mark.parametrize("tool_dir", tool_dirs(), ids=lambda p: Path(p).name)
def test_pak_long_rsp_line_spills_into_more_packets(tool_dir, tmp_path):
    # rsp lines are read 1023 bytes at a time: the spill past that is a packet of its own
    (tmp_path / "a.txt").write_bytes(b"aaa")
    (tmp_path / "l.rsp").write_bytes(b"<NULL>" + b"x" * 1018 + b"\na.txt\n")
    assert run(tool_dir, "pak", ["-f", "o.pak", "-r", "l.rsp"], tmp_path).returncode == 0
    assert run(tool_dir, "pak", ["-d", "-f", "o.pak", "-p", "un"], tmp_path).returncode == 0
    assert sorted(p.name for p in (tmp_path / "un").iterdir()) == ["packet_0", "packet_1", "packet_2"]
    assert (tmp_path / "un" / "packet_2").read_bytes() == b"aaa"


# Record-boundary cases: a spill at, before and after the 1023-byte mark, CR on either side of it,
# NUL bytes, and a last line with no newline. Each maps to (rsp bytes, packet count, packets holding a.txt),
# the numbers the tool gave before the S25 rewrite.
LONG_RSP_CASES = {
    "spill_null": (b"<NULL>" + b"x" * 1018 + b"\na.txt\n", 3, [2]),
    "exact_1023_crlf": (b"q" * 1023 + b"\r\na.txt\r\n", 2, [1]),
    "exact_1022_crlf": (b"q" * 1022 + b"\r\na.txt\r\n", 2, [1]),
    "spill_into_name": (b"z" * 1023 + b"a.txt\n<NULL>\n", 3, [1]),
    "two_spills": (b"y" * 2100 + b"\na.txt\n", 4, [3]),
    "nul_byte": (b"a.txt\x00junk\n<NULL>\x00\na.txt\n", 3, [0, 2]),
    "cr_at_eof": (b"a.txt\n\r", 2, [0]),
    "spill_cr": (b"w" * 1022 + b"\r\na.txt\n", 2, [1]),
    "cr_then_nul": (b"a.txt\r\x00\n", 1, [0]),
    "leading_nul": (b"\x00\na.txt\n", 1, [0]),
}


def pack_long_rsp_case(tool_dir, work, rsp):
    work.mkdir(parents=True)
    (work / "a.txt").write_bytes(b"aaa")
    (work / "l.rsp").write_bytes(rsp)
    codes = [run(tool_dir, "pak", ["-f", "o.pak", "-r", "l.rsp"], work).returncode,
             run(tool_dir, "pak", ["-d", "-f", "o.pak", "-p", "un"], work).returncode]
    return codes, work / "un"


@pytest.mark.parametrize("tool_dir", tool_dirs(), ids=lambda p: Path(p).name)
@pytest.mark.parametrize("case", sorted(LONG_RSP_CASES))
def test_pak_long_rsp_records(tool_dir, case, tmp_path):
    rsp, count, holding = LONG_RSP_CASES[case]
    codes, un = pack_long_rsp_case(tool_dir, tmp_path / "w", rsp)
    assert codes == [0, 0]
    assert sorted(p.name for p in un.iterdir()) == sorted(f"packet_{n}" for n in range(count))
    assert [n for n in range(count) if (un / f"packet_{n}").read_bytes() == b"aaa"] == holding


def test_pak_long_rsp_lines_match_baseline(tmp_path):
    if not BASELINE:
        pytest.skip("no baseline dir")
    for case, (rsp, _, _) in LONG_RSP_CASES.items():
        seen = []
        for index, tool_dir in enumerate(tool_dirs()):
            codes, un = pack_long_rsp_case(tool_dir, tmp_path / case / f"t{index}", rsp)
            seen.append((codes, hashlib.sha256((un.parent / "o.pak").read_bytes()).hexdigest(), unpacked_sizes(un)))
        assert seen[0] == seen[1], case


@pytest.mark.parametrize("tool_dir", tool_dirs(), ids=lambda p: Path(p).name)
def test_pak_failures(tool_dir, tmp_path):
    assert run(tool_dir, "pak", ["-f", "o.pak", "-r", "nothere.rsp"], tmp_path).returncode in FAILED_EXIT
    assert run(tool_dir, "pak", ["-d", "-f", "nothere.pak"], tmp_path).returncode in FAILED_EXIT


def test_pak_edge_outputs_match_baseline(tmp_path):
    if not BASELINE:
        pytest.skip("no baseline dir")
    seen = []
    for index, tool_dir in enumerate(tool_dirs()):
        work = tmp_path / f"e{index}"
        (work / "res").mkdir(parents=True)
        (work / "res" / "x.txt").write_bytes(b"xx")
        (work / "res" / "l.rsp").write_bytes(b"X.TXT\r\n<NULL>trailing\nnone.bin\n  \nx.txt   \n")
        codes = [run(tool_dir, "pak", ["-f", "o.pak", "-r", "res/l.rsp"], work).returncode,
                 run(tool_dir, "pak", ["-d", "-f", "o.pak", "-p", "un"], work).returncode]
        digest = hashlib.sha256((work / "o.pak").read_bytes()).hexdigest()
        sizes = unpacked_sizes(work / "un")
        codes += [run(tool_dir, "pak", ["-f", "o.pak", "-r", "nothere.rsp"], work).returncode,
                  run(tool_dir, "pak", ["-d", "-f", "nothere.pak"], work).returncode]
        seen.append((codes, digest, sizes))
    assert seen[0] == seen[1]


# ---------------------------------------------------------------------------
# makefst (INFRA-06.2 S25)
# ---------------------------------------------------------------------------

def make_fst_inputs(root):
    root.mkdir(parents=True, exist_ok=True)
    (root / "Top.TXT").write_bytes(b"top level\n")
    (root / "data").mkdir(exist_ok=True)
    (root / "data" / "b.bin").write_bytes(bytes((i * 29 + 5) & 0xFF for i in range(7000)))
    (root / "data" / "zero.dat").write_bytes(b"")
    (root / "data" / "deep").mkdir(exist_ok=True)
    (root / "data" / "deep" / "Mixed.Case").write_bytes(b"deep\n")
    (root / "list.rsp").write_bytes(b"data\\b.bin\r\nTop.TXT  \r\n\r\ndata/deep/Mixed.Case\n")


def tree_files(directory):
    return {p.relative_to(directory).as_posix(): p.read_bytes() for p in sorted(directory.rglob("*")) if p.is_file()}


FST_SCENARIOS = {
    "scan": ["-f", "o.fst"],
    "scan_sub": ["-f", "o.fst", "-p", "data"],
    "scan_mount": ["-f", "o.fst", "-p", "data", "-m", "mnt\\sub"],
    "rsp": ["-f", "o.fst", "-rsp", "list.rsp"],
    "rsp_mount": ["-f", "o.fst", "-rsp", "list.rsp", "-m", "pre"],
    "compress_flag": ["-c", "-f", "o.fst"],
}


@pytest.mark.parametrize("tool_dir", tool_dirs(), ids=lambda p: Path(p).name)
def test_makefst_roundtrip_scan(tool_dir, tmp_path):
    src = tmp_path / "src"
    make_fst_inputs(src)
    assert run(tool_dir, "makefst", ["-f", "../o.fst", "-p", "."], src).returncode == 0
    assert run(tool_dir, "makefst", ["-d", "-f", "o.fst", "-p", "out"], tmp_path).returncode == 0
    assert tree_files(tmp_path / "out") == {k.lower(): v for k, v in tree_files(src).items()}


@pytest.mark.parametrize("tool_dir", tool_dirs(), ids=lambda p: Path(p).name)
def test_makefst_roundtrip_rsp_and_mount(tool_dir, tmp_path):
    make_fst_inputs(tmp_path)
    assert run(tool_dir, "makefst", ["-f", "o.fst", "-rsp", "list.rsp", "-m", "pre"], tmp_path).returncode == 0
    assert run(tool_dir, "makefst", ["-d", "-f", "o.fst", "-p", "out"], tmp_path).returncode == 0
    assert tree_files(tmp_path / "out") == {
        "pre/data/b.bin": (tmp_path / "data" / "b.bin").read_bytes(),
        "pre/top.txt": b"top level\n",
        "pre/data/deep/mixed.case": b"deep\n",
    }


@pytest.mark.parametrize("tool_dir", tool_dirs(), ids=lambda p: Path(p).name)
def test_makefst_usage_and_failures(tool_dir, tmp_path):
    make_fst_inputs(tmp_path)
    no_archive = run(tool_dir, "makefst", [], tmp_path)
    assert no_archive.returncode in FAILED_EXIT
    assert b"Usage: " in no_archive.stdout and b"-f <archive>" in no_archive.stdout
    assert run(tool_dir, "makefst", ["-f"], tmp_path).returncode in FAILED_EXIT
    assert run(tool_dir, "makefst", ["-x", "1", "-f", "o.fst"], tmp_path).returncode in FAILED_EXIT
    bad = run(tool_dir, "makefst", ["-d", "-f", "nothere.fst"], tmp_path)
    assert bad.returncode in FAILED_EXIT and b"Could not extract the FST archive." in bad.stderr
    (tmp_path / "up.rsp").write_bytes(b"../x\n")
    up = run(tool_dir, "makefst", ["-f", "o2.fst", "-rsp", "up.rsp"], tmp_path)
    assert up.returncode in FAILED_EXIT and b"Could not create the FST archive." in up.stderr
    (tmp_path / "gone.rsp").write_bytes(b"gone.txt\n")
    assert run(tool_dir, "makefst", ["-f", "o3.fst", "-rsp", "gone.rsp"], tmp_path).returncode in FAILED_EXIT
    assert run(tool_dir, "makefst", ["-f", "o4.fst", "-rsp", "nothere.rsp"], tmp_path).returncode in FAILED_EXIT


def test_makefst_outputs_match_baseline(tmp_path):
    if not BASELINE:
        pytest.skip("no baseline dir")
    results = []
    for index, tool_dir in enumerate(tool_dirs()):
        work = tmp_path / f"f{index}"
        make_fst_inputs(work)
        row = {}
        for name, args in FST_SCENARIOS.items():
            result = run(tool_dir, "makefst", args, work)
            out = work / "o.fst"
            row[name] = (result.returncode, hashlib.sha256(out.read_bytes()).hexdigest() if out.exists() else None)
            out.unlink(missing_ok=True)
        run(tool_dir, "makefst", ["-f", "r.fst", "-rsp", "list.rsp", "-m", "pre"], work)
        row["unpack"] = (run(tool_dir, "makefst", ["-d", "-f", "r.fst", "-p", "out"], work).returncode,
                         tree_files(work / "out"))
        results.append(row)
    assert results[0] == results[1]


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


@pytest.mark.parametrize("tool_dir", tool_dirs(), ids=lambda p: Path(p).name)
def test_aseconv_missing_meshes_leave_no_output(tool_dir, tmp_path):
    make_ase_inputs(tmp_path)
    code, _, outputs = run_scenario(tool_dir, tmp_path, SCENARIOS["file_plain"])
    assert (code, outputs) == (0, [])
    assert list((tmp_path / "out").iterdir()) == []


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


# ---------------------------------------------------------------------------
# makersp: the list of files that match the patterns
# ---------------------------------------------------------------------------

FAILED = 4294967295 if sys.platform == "win32" else 255  # exit status -1
MAKERSP = ["-rsp", "o", "-p", "src"]


def make_rsp_inputs(root):
    for name in ("a.txt", "b.txt", "note.dat", "sub/c.txt"):
        (root / "src" / name).parent.mkdir(parents=True, exist_ok=True)
        (root / "src" / name).write_bytes(b"x")
    (root / "src" / "dir.txt").mkdir()


@pytest.mark.parametrize("tool_dir", tool_dirs(), ids=lambda p: Path(p).name)
@pytest.mark.parametrize("patterns, listed", [
    (["*.txt"], ["a.txt", "b.txt"]),
    (["sub/*.txt", "*.dat"], ["sub/c.txt", "note.dat"]),
    pytest.param(["sub\\*.txt"], ["sub\\c.txt"], marks=pytest.mark.skipif(sys.platform != "win32", reason="Windows separator")),
    (["nomatch*"], []),
    (["*.txt", "*.txt"], ["a.txt", "b.txt", "a.txt", "b.txt"]),
], ids=["wildcard", "in_order", "backslash", "no_match", "twice"])
def test_makersp_lists_matching_files(tool_dir, tmp_path, patterns, listed):
    make_rsp_inputs(tmp_path)
    result = run(tool_dir, "makersp", MAKERSP + [arg for pattern in patterns for arg in ("-w", pattern)], tmp_path)
    assert result.returncode == 0
    lines = (tmp_path / "o").read_bytes().decode().splitlines(keepends=True)
    if sys.platform != "win32":  # the directory order is not fixed there
        lines, listed = sorted(lines), sorted(listed)
    assert lines == [name + os.linesep for name in listed]


@pytest.mark.parametrize("tool_dir", tool_dirs(), ids=lambda p: Path(p).name)
def test_makersp_errors(tool_dir, tmp_path):
    make_rsp_inputs(tmp_path)
    for args in ([], MAKERSP, MAKERSP + ["-w"]):
        usage = run(tool_dir, "makersp", args, tmp_path)
        assert usage.returncode == FAILED and b"-rsp <file> -p <directory> -w <pattern>" in usage.stdout
    unknown = run(tool_dir, "makersp", ["-x", "1"], tmp_path)
    assert (unknown.returncode, unknown.stdout, unknown.stderr) == (FAILED, b"", b"")
    unwritable = run(tool_dir, "makersp", ["-rsp", "nodir/o", "-p", "src", "-w", "*.txt"], tmp_path)
    assert unwritable.returncode == FAILED
    assert unwritable.stderr.strip() == b"Cannot write response file: nodir/o"
    assert [p.name for p in tmp_path.iterdir()] == ["src"]


# ---------------------------------------------------------------------------
# string library: the stock texts by id
# ---------------------------------------------------------------------------

STRINGS = TOOLS.parent / "res" / {"win32": "mc2res_64.dll", "darwin": "libmc2res_64.dylib"}.get(sys.platform, "libmc2res_64.so")
STRINGS_SOURCE = "res/res_conv/strings.res.cpp"


def string_library():
    reason = skip_reason("string library", built=STRINGS, source=STRINGS_SOURCE)
    if reason:
        pytest.skip(reason)
    library = ctypes.CDLL(str(STRINGS))
    library.getStringById.argtypes, library.getStringById.restype = [ctypes.c_uint], ctypes.c_char_p
    return library, library.getStringById


def test_string_library_lookup():
    library, text = string_library()

    def texts():  # id 0 means "no string", so the table starts at 1
        return {id_: text(id_) for id_ in range(1, 70001) if text(id_) is not None}

    assert texts() == {}
    library.initStringResources()
    table = texts()
    assert len(table) == 3990
    assert table[10000] == b"Grasslands Accent 2 (Forest Floor)"
    assert table[60049] == b"Only Airstrikes, Sensor Probes and Salvage Craft are available."
    assert max(table[45204]) > 0x7F
    assert not table.keys() & {1, 9999, 28112, 60050}  # 28112 has a name but no text
    assert text(4294967295) is None
    library.initStringResources()
    assert texts() == table
    library.freeStringResources()
    assert texts() == {}
    library.initStringResources()
    assert texts() == table
    library.freeStringResources()


def test_string_library_has_no_text_for_id_zero():
    library, text = string_library()
    library.initStringResources()
    try:
        assert text(0) is None
    finally:
        library.freeStringResources()


def test_string_table_has_no_text_for_id_zero():
    """The compiled DLL table must reserve zero for missing strings."""
    header = (REPO / "res/strings.res.h").read_text()
    table = (REPO / "res/res_conv/strings.res.cpp").read_text()
    ids = {name: int(value) for name, value in
           re.findall(r"^\s*(\w+)\s*=\s*(\d+)\s*,", header, re.M)}
    rows = re.findall(r'\{\s*(\w+)\s*,\s*"', table)
    assert rows, "resource table parser found no records"
    values = [ids[name] if name in ids else int(name) for name in rows]
    assert 0 not in values, "id zero must have no text in the DLL resource table"
    assert len(values) == 3990
