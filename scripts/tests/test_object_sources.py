"""The compile cache never hands out an object that was compiled from other sources than the ones on disk (12-22: slot08 got the object of an old
header under the key of the new one). A fake cache and hand-made objects cover each case; the last test does it with the real sccache and cl on a
private cache folder and server port."""
import hashlib
import inspect
import io
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import time
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import cc_launcher
import configure_ninja as cn
import console_child
import deps_guard
import object_sources

OLD, NEW = b"typedef __int64 victim_t;\n", b"typedef int victim_t;\n"
OTHER = "A:/Games/mc2-slot98"   # a checkout that does not exist; the cache entry was made there


def coff(files, bigobj=False, table=True, kind=3):
    """A COFF object whose .debug$S records these (path, content) pairs the way cl does; the content is its 'code' too."""
    names, sums = b"\0", b""
    for path, data in files:
        digest = b"" if data is None else {1: hashlib.md5, 3: hashlib.sha256}[kind](data).digest()
        sums += struct.pack("<IBB", len(names), len(digest), kind if digest else 0) + digest
        sums += b"\0" * (-len(sums) % 4)
        names += str(path).encode() + b"\0"
    debug = struct.pack("<I", 4) + struct.pack("<II", 0xF1, 5) + b"other\0\0\0"
    if table:
        debug += struct.pack("<II", 0xF4, len(sums)) + sums + struct.pack("<II", 0xF3, len(names)) + names
    code = b"|".join(d or b"" for _, d in files)
    head = 56 if bigobj else 20
    at = head + 80
    sections = b"".join(struct.pack("<8sIIIIIIHHI", n, 0, 0, len(d), p, 0, 0, 0, 0, 0)
                        for n, d, p in ((b".text", code, at), (b".debug$S", debug, at + len(code))))
    header = (struct.pack("<HHHHI16sIIIIIII", 0, 0xFFFF, 2, 0x8664, 0, b"", 0, 0, 0, 0, 2, 0, 0) if bigobj
              else struct.pack("<HHIIIHH", 0x8664, 2, 0, 0, 0, 0, 0))
    assert len(header) == head
    return header + sections + code + debug


class FakeCache:
    """Stands in for `sccache cl ...`: replays its one entry, or 'compiles' the files on disk and stores that."""

    def __init__(self, own):
        self.own, self.entry, self.calls, self.after_read, self.table = own, None, [], lambda: None, True
        self.sources = ["src/a.cpp", "inc/victim.h"]

    def run(self, cmd, stdout=None, env=None, **_kw):
        cached, out = cmd[0] == "sccache", next(a[3:] for a in cmd if a.startswith("/Fo"))
        fresh = not cached or (env or {}).get("SCCACHE_RECACHE") == "1"
        self.calls.append("direct" if not cached else "cache-fresh" if fresh else "cache")
        self.last_out = out
        if fresh or self.entry is None:
            made = coff([(f"{self.own}/{s}", (Path(self.own) / s).read_bytes()) for s in self.sources], table=self.table)
            self.after_read()
            made = (made, f"Note: including file: {self.own}/inc/victim.h\r\n".encode())
            if cached:
                self.entry = made
        else:
            made = self.entry
        Path(out).write_bytes(made[0])
        return subprocess.CompletedProcess(cmd, 0, stdout=made[1])


@pytest.fixture
def checkout(tmp_path, monkeypatch):
    own = tmp_path / "mc2-own"
    for d in ("src", "inc", "build64-ninja"):
        (own / d).mkdir(parents=True)
    (own / "src/a.cpp").write_bytes(b'#include "inc/victim.h"\n')
    (own / "inc/victim.h").write_bytes(NEW)
    monkeypatch.chdir(own / "build64-ninja")
    monkeypatch.setenv("SCCACHE_DIR", str(tmp_path / "cache"))
    fake = FakeCache(own.as_posix())
    monkeypatch.setattr(cc_launcher.subprocess, "run", fake.run)

    def launch(*flags):
        out = io.TextIOWrapper(io.BytesIO())
        monkeypatch.setattr(sys, "stdout", out)
        monkeypatch.setattr(sys, "argv", ["cc_launcher.py", own.as_posix(), "sccache", "cl.exe", *(flags or ("/Z7",)), "/Foa.obj", "-c", "a.cpp"])
        rc = cc_launcher.main()
        return rc, out.buffer.getvalue().decode()
    fake.launch, fake.obj = launch, own / "build64-ninja" / "a.obj"
    return fake


def entry_of(files):
    return coff([(f"{OTHER}/{p}", d) for p, d in files]), f"Note: including file: {OTHER}/inc/victim.h\r\n".encode()


def test_recorded_reads_both_object_formats_and_survives_damage():
    files = [("A:/x/a.cpp", b"int a;"), ("A:/x/empty.h", b""), ("compiler internal", None)]
    for big in (False, True):
        got = object_sources.recorded(coff(files, bigobj=big))
        assert [(p, k) for p, k, _ in got] == [("A:/x/a.cpp", 3), ("A:/x/empty.h", 3), ("compiler internal", 0)]
        assert got[1][2] == hashlib.sha256(b"").digest()
    blob = coff(files)
    assert object_sources.recorded(coff(files, table=False)) == []
    for cut in range(0, len(blob), 7):
        object_sources.recorded(blob[:cut])   # never raises
    assert object_sources.recorded(b"\0\0\xff\xff\0\0" + b"\0" * 60) == []   # /GL code


def test_entry_built_from_an_old_header_is_not_used_and_is_replaced(checkout):
    """The 12-22 fault: the key says NEW (this tree's header), the object was compiled from OLD."""
    checkout.entry = entry_of([("src/a.cpp", b'#include "inc/victim.h"\n'), ("inc/victim.h", OLD)])
    rc, out = checkout.launch()
    assert rc == 0 and checkout.calls == ["cache", "cache-fresh"]
    assert NEW in checkout.obj.read_bytes() and OLD not in checkout.obj.read_bytes()
    assert NEW in checkout.entry[0]          # the next checkout gets the right one
    assert "victim.h" in out and "compiled again" in out
    checkout.calls.clear()
    assert checkout.launch()[0] == 0 and checkout.calls == ["cache"]


def test_right_entry_of_another_checkout_is_used_at_once(checkout):
    checkout.entry = entry_of([("src/a.cpp", b'#include "inc/victim.h"\n'), ("inc/victim.h", NEW)])
    rc, out = checkout.launch()
    assert rc == 0 and checkout.calls == ["cache"] and "compiled again" not in out
    assert checkout.obj.read_bytes() == checkout.entry[0]


def test_line_ends_alone_do_not_cost_a_compile(checkout):
    checkout.entry = entry_of([("src/a.cpp", b'#include "inc/victim.h"\r\n'), ("inc/victim.h", NEW)])
    assert checkout.launch()[0] == 0 and checkout.calls == ["cache"]


def test_entry_that_names_a_file_this_checkout_lacks_is_not_used(checkout):
    checkout.entry = entry_of([("src/a.cpp", b'#include "inc/victim.h"\n'), ("inc/victim.h", NEW), ("inc/gone.h", b"int g;")])
    assert checkout.launch()[0] == 0 and checkout.calls == ["cache", "cache-fresh"]


def test_a_compile_never_writes_the_object_name_ninja_knows_before_the_check(checkout):
    """A compile that outlived its killed build writes only its own file: it cannot replace the object of the next build."""
    checkout.obj.write_bytes(b"object of a later build")
    seen = []
    checkout.after_read = lambda: seen.append(checkout.obj.read_bytes())
    assert checkout.launch()[0] == 0
    assert checkout.last_out != "a.obj" and seen == [b"object of a later build"]
    assert [p.name for p in checkout.obj.parent.iterdir()] == ["a.obj"]   # no private file stays


def test_a_tree_that_keeps_changing_fails_the_compile(checkout):
    header = Path(checkout.own) / "inc/victim.h"
    checkout.after_read = lambda: header.write_bytes(header.read_bytes() + b"// again\n")
    rc, out = checkout.launch()
    assert rc == 1 and "keep changing" in out and not checkout.obj.exists()
    assert list(checkout.obj.parent.iterdir()) == []


def test_a_record_that_never_matches_costs_time_but_not_the_build(checkout, monkeypatch):
    """Compiled twice from files nobody touched: right, whatever its record says."""
    past = time.time() - 100
    for s in checkout.sources:
        os.utime(Path(checkout.own) / s, (past, past))
    monkeypatch.setattr(object_sources, "same_content", lambda path, *_a: not path.endswith("victim.h"))
    assert checkout.launch()[0] == 0 and checkout.obj.exists()
    assert checkout.calls == ["cache", "cache-fresh", "cache-fresh"]


def test_object_without_a_record_never_comes_from_the_cache(checkout):
    checkout.entry = entry_of([("src/a.cpp", b""), ("inc/victim.h", OLD)])
    assert checkout.launch("/O2")[0] == 0 and checkout.calls == ["direct"]      # no debug info asked for
    checkout.calls.clear()
    checkout.table = False
    checkout.entry = coff([(f"{OTHER}/inc/victim.h", OLD)], table=False), b""
    assert checkout.launch("/Z7", "/GL")[0] == 0 and checkout.calls == ["cache", "direct"]
    assert NEW in checkout.obj.read_bytes()


def test_generated_header_is_compared_with_the_copy_of_this_build_tree(tmp_path):
    own = tmp_path / "mc2-own"
    for tree, text in (("build64-ninja", "stale"), ("build-cc-tests", "live")):
        (own / tree / "generated").mkdir(parents=True)
        (own / tree / "generated/g.h").write_text(text)
    files = object_sources.Files(str(own), str(own / "build-cc-tests"), lambda path: path)
    here, counts, missing = files.source(str(own / "build64-ninja/generated/g.h"))
    assert Path(here).read_text() == "live" and counts and not missing
    same = str(own / "build-cc-tests/generated/g.h")
    assert files.source(same)[0] == same


def test_a_folder_is_searched_once_but_a_file_missing_from_it_is_still_found_out(tmp_path):
    """The mapping remembers folders. A header that only the other checkout has must not be taken for its neighbour's sibling here."""
    own, other = tmp_path / "mc2-own", tmp_path / "mc2-other"
    for root, names in ((own, ("a.h", "b.h")), (other, ("a.h", "b.h", "gone.h"))):
        (root / "inc").mkdir(parents=True)
        for name in names:
            (root / "inc" / name).write_text(name)
    searched = []

    def search(path):
        searched.append(path)
        mine = path.replace("mc2-other", "mc2-own")
        return mine if Path(mine).is_file() else path

    files = object_sources.Files(str(own), str(own / "build64-ninja"), search)
    got = [files.printed(str(other / "inc" / n)) for n in ("a.h", "b.h", "gone.h")]
    assert [g[0] for g in got] == [str(own / "inc/a.h"), str(own / "inc/b.h"), str(other / "inc/gone.h")]
    assert len(searched) == 2   # a.h, and gone.h because it is not beside a.h
    assert object_sources.deps_guard.is_foreign(got[2][0], str(own)) == got[2][2]


def test_remembered_hashes_notice_an_edit_of_the_same_size(tmp_path):
    f = tmp_path / "x.h"
    f.write_bytes(b"int a;")
    os.utime(f, (1_700_000_000, 1_700_000_000))
    for n in range(25):
        g = tmp_path / f"{n}.h"
        g.write_bytes(b"%d" % n)
        os.utime(g, (1_700_000_000, 1_700_000_000))
    first = object_sources.SourceHashes(str(tmp_path))
    old = first.sha256(str(f))
    for n in range(25):
        first.sha256(str(tmp_path / f"{n}.h"))
    first.save()
    assert (tmp_path / object_sources.HASHES).exists()
    f.write_bytes(b"int b;")   # as git does: other content, same size, a new time
    second = object_sources.SourceHashes(str(tmp_path))
    assert str(f) in second.known and second.sha256(str(f)) == hashlib.sha256(b"int b;").digest() != old
    (tmp_path / object_sources.HASHES).write_bytes(b"damaged")
    assert object_sources.SourceHashes(str(tmp_path)).sha256(str(f)) == hashlib.sha256(b"int b;").digest()


def test_guard_deletes_an_object_that_looks_new_but_was_built_from_an_old_header(checkout):
    """Ninja compares times only: this object is younger than every header, so Ninja would keep it."""
    own, tree = Path(checkout.own), checkout.obj.parent
    (tree / ".ninja_deps").write_bytes(b"x")
    source = (own / "src/a.cpp").read_bytes()
    files = lambda header: [(own / "src/a.cpp", source), (own / "inc/victim.h", header)]
    good, wrong = tree / "good.obj", tree / "wrong.obj"
    good.write_bytes(coff(files(NEW)))
    wrong.write_bytes(coff(files(OLD)))
    (tree / "none.obj").write_bytes(coff(files(OLD), table=False))
    assert object_sources.guard_before(tree, own) == 1
    assert good.exists() and not wrong.exists()
    # later runs read only what was written since
    wrong.write_bytes(coff(files(OLD)))
    past = time.time() - 1000
    os.utime(wrong, (past, past))
    assert object_sources.guard_before(tree, own) == 0 and wrong.exists()
    os.utime(wrong)
    assert object_sources.guard_before(tree, own) == 1 and not wrong.exists()


def test_launcher_revision_follows_the_path_rewriting_only():
    """LAUNCHER_REV makes every build tree configure and compile again, so it is a constant. When this fails, the code that writes header paths into
    .ninja_deps changed: give configure_ninja.LAUNCHER_REV a new value (unless the paths written stay the same) and put the new hash here."""
    code = "".join(inspect.getsource(f) for f in (cc_launcher.norm, cc_launcher.include_dirs, cc_launcher.outside_dirs, cc_launcher.remap,
                                                  cc_launcher.rewrite_output, object_sources.Files.printed, deps_guard.is_foreign))
    assert hashlib.sha256(code.encode()).hexdigest()[:16] == "8dc4be8343829eeb"
    assert cn.launcher_rev() == "9e0769038638a8f6"


# ---- the real thing ----
SPIN = "constexpr unsigned spin(){unsigned x=1;for(unsigned i=0;i<900000u;++i)x=x*1664525u+1013904223u;return x;}\nstatic_assert(spin()!=0u);\n"
USE = '#include "inc/victim.h"\nconst char* name(){return NAME;}\n'


class RealCache:
    """A private sccache server with its own folder and port; two checkouts that share its keys."""

    def __init__(self, tmp):
        import psutil
        self.psutil, self.tmp = psutil, tmp
        shown = subprocess.run(f'call "{cn.VCVARS}" >nul 2>&1 && set', shell=True, capture_output=True, text=True,
                               **console_child.child_kwargs(redirected=True)).stdout
        self.env = {k: v for k, _, v in (ln.partition("=") for ln in shown.splitlines()) if k and not k.upper().startswith("SCCACHE")}
        with socket.socket() as s:
            s.bind(("127.0.0.1", 0))
            port = s.getsockname()[1]
        self.trees = [tmp / "mc2-one", tmp / "mc2-two"]
        self.env.update(SCCACHE_DIR=str(tmp / "cache"), SCCACHE_SERVER_PORT=str(port), SCCACHE_CACHE_SIZE="200M", SCCACHE_DIRECT="false",
                        SCCACHE_IDLE_TIMEOUT="120", SCCACHE_BASEDIRS=";".join(t.as_posix() for t in self.trees))
        self.cl = shutil.which("cl", path=next(v for k, v in self.env.items() if k.upper() == "PATH"))

    def sccache(self, *args):
        return subprocess.run([cn.SCCACHE_EXE, *args], env=self.env, capture_output=True, text=True, **console_child.child_kwargs(redirected=True)).stdout

    def checkouts(self, source, text):
        for t in self.trees:
            for d in ("inc", "src", "build64-ninja"):
                (t / d).mkdir(parents=True, exist_ok=True)
            (t / "src/a.cpp").write_text(source)
            self.header(t, text)

    @staticmethod
    def header(tree, text):
        (tree / "inc/victim.h").write_text(f'#define NAME "{text}"\n')

    def start(self, tree):
        cmd = [sys.executable, "-S", "-E", cc_launcher.__file__, tree.as_posix(), cn.SCCACHE_EXE, self.cl, "/nologo", "/TP", "/Z7", "/std:c++20",
               "/constexpr:steps100000000", "/showIncludes", f"/I{tree}", "/Foa.obj", "-c", str(tree / "src/a.cpp")]
        return subprocess.Popen(cmd, cwd=tree / "build64-ninja", env=self.env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                **console_child.child_kwargs(redirected=True))

    def build(self, tree):
        p = self.start(tree)
        out = p.communicate(timeout=120)[0].decode("mbcs", "replace")
        assert p.returncode == 0, out
        return self.name(tree), "compiled again" in out

    @staticmethod
    def name(tree):
        blob = (tree / "build64-ninja/a.obj").read_bytes()
        return next((n for n in ("OLD", "NEW") if n.encode() + b"\0" in blob), None)

    def compiler(self, launcher):
        """The cl process that writes the object (the preprocessor run, which makes the key, is over)."""
        end = time.monotonic() + 60
        while time.monotonic() < end and launcher.poll() is None:
            for p in self.psutil.process_iter(["name"]):
                if (p.info["name"] or "").lower() == "cl.exe":
                    try:
                        line = " ".join(p.cmdline())
                    except self.psutil.Error:
                        continue
                    if "-Fo" in line and str(self.tmp).lower() in line.lower():
                        return p
        raise AssertionError("no compile seen")

    def writes(self, n):
        end = time.monotonic() + 60
        while time.monotonic() < end:
            if json.loads(self.sccache("-s", "--stats-format", "json"))["stats"]["cache_writes"] >= n:
                return True
        return False


@pytest.fixture
def real(tmp_path):
    if os.name != "nt" or not os.path.isfile(cn.VCVARS) or not os.path.isfile(cn.SCCACHE_EXE):
        pytest.skip("needs cl.exe and sccache.exe")
    pytest.importorskip("psutil")
    cache = RealCache(tmp_path)
    cache.sccache("--start-server")
    yield cache
    cache.sccache("--stop-server")


def test_real_tree_switched_during_the_compile(real):
    """The key is made from NEW, cl reads OLD: the entry is wrong, nobody else gets it."""
    one, two = real.trees
    real.checkouts(SPIN + USE, "NEW")
    p = real.start(one)
    real.compiler(p)
    real.header(one, "OLD")
    p.communicate(timeout=120)
    assert p.returncode == 0 and real.name(one) == "OLD"      # right for this tree as it is now
    assert real.writes(1)
    assert real.build(two) == ("NEW", True)                   # the wrong entry was there, and was replaced
    assert real.writes(2)
    real.header(one, "NEW")
    assert real.build(one) == ("NEW", False)


def test_real_launcher_killed_and_tree_switched(real):
    """Only the launcher dies; its sccache client goes on, stores the wrong entry and writes its object after the next build made the right one."""
    one, two = real.trees
    real.checkouts(USE + SPIN, "NEW")
    assert real.build(two) == ("NEW", False)
    real.header(one, "OLD")
    p = real.start(one)
    orphan = real.compiler(p)
    while orphan.is_running() and orphan.cpu_times().user < 0.3:   # past its first line, which reads the header
        pass
    p.kill()
    p.wait()
    real.header(one, "NEW")
    assert real.build(one) == ("NEW", False)
    assert real.writes(2)                                     # the orphan is done
    assert real.name(one) == "NEW"
