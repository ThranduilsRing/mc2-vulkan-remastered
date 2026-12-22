"""Self-tests for cxx17_ratchet (run: py -3 tools/cxx17_ratchet/test_cxx17_ratchet.py)."""
import io
import os
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cxx17_ratchet as r  # noqa: E402
import os as _os, sys as _sys  # noqa: E401
_sys.path.append(_os.path.join(_os.path.dirname(_os.path.abspath(__file__)), "..", "..", "scripts"))
import console_child  # noqa: E402  (windowless console children without a conhost each; scripts/console_child.py)


def hits(src, path="x.cpp"):
    return r.scan_text(src, path)


def n(src, idiom, path="x.cpp"):
    return len(hits(src, path).get(idiom, []))


class Idioms(unittest.TestCase):
    def test_platform_c_api_exemptions_are_narrow(self):
        src = "int mc2_stat(const char* path) { return -1; }\nGetFileAttributesA(path);\nnew Foo;\n"
        for idiom in ("LG05", "LG06", "LG11"):
            self.assertGreater(n(src, idiom, "GameOS/src/ordinary.cpp"), 0)
            self.assertEqual(n(src, idiom, "GameOS/src/platform_io.cpp"), 0)
        self.assertEqual(n(src, "LG03", "GameOS/src/platform_io.cpp"), 1)
        self.assertGreater(n(src, "LG05", "GameOS/include/platform_stdlib.h"), 0)

    def test_lg01(self):
        self.assertEqual(n("T* p = NULL;\n// NULL in comment\nconst char* s = \"NULL\";\n", "LG01"), 1)
        self.assertEqual(n("#define NULL 0\nnullptr;\n", "LG01"), 0)

    def test_lg02(self):
        self.assertEqual(n("typedef unsigned int u;\nusing v = int;\n", "LG02"), 1)

    def test_lg03(self):
        self.assertEqual(n("Foo* f = new Foo;\ndelete f;\ndelete[] a;\n", "LG03"), 3)
        self.assertEqual(n("void* operator new(size_t);\nFoo(const Foo&) = delete;\nnew (buf) Foo;\n", "LG03"), 0)
        self.assertEqual(n("p = new Foo;\n", "LG03", "mclib/heap.cpp"), 0)

    def test_lg03_allowlist_is_explicit_paths_not_names(self):
        for p in ("mclib/mlr/mlrtexturepool.cpp", "mclib/stuff/memorystream.cpp", "x/heap.cpp", "GameOS/gameos/arena_util.cpp"):
            self.assertEqual(n("p = new Foo;\n", "LG03", p), 1, p)
        for p, why in r.ALLOC_ALLOWLIST.items():
            self.assertEqual(n("p = new Foo;\n", "LG03", p), 0, p)
            self.assertTrue(why.strip(), p)

    def test_inc_files_are_scanned(self):
        self.assertIn(".inc", r.EXTS)
        self.assertTrue(r._wanted("mclib/file_mod.inc", ["mclib"]))
        self.assertGreater(n("const char* a = 0;\nGetFileAttributesA(p);\n", "LG11", "mclib/file_mod.inc"), 0)

    def test_lg04(self):
        src = "enum Kind { A, B };\nstruct V {\n  Kind kind;\n  union { int i; float f; };\n};\n"
        self.assertEqual(n(src, "LG04"), 1)
        self.assertEqual(n("switch (obj->type) {\n", "LG04"), 1)
        self.assertEqual(n("switch (x) {\n", "LG04"), 0)

    def test_lg05(self):
        self.assertEqual(n("bool findThing(int id, Thing& out);\n", "LG05"), 1)
        self.assertEqual(n("bool findThing(int id, const Thing& in);\n", "LG05"), 0)
        self.assertEqual(n("int f() {\n  return -1;\n}\n", "LG05"), 1)
        self.assertEqual(n("Foo* findFoo(int i)\n{\n  return nullptr;\n}\n", "LG05"), 1)
        self.assertEqual(n("Foo* make()\n{\n  return nullptr;\n}\n", "LG05"), 0)

    def test_lg06(self):
        self.assertEqual(n("void load(const char* name, int a);\n", "LG06"), 1)
        self.assertEqual(n("void load(const std::string& name);\n", "LG06"), 1)
        self.assertEqual(n("void load(std::string_view name);\nconst char* g = x;\n", "LG06"), 0)
        self.assertEqual(n("void load(mc2::czstring name, int a);\n", "LG06"), 0)

    def test_lg07(self):
        self.assertEqual(n("template<class T, class = std::enable_if_t<X<T>>> void f();\n", "LG07"), 1)
        self.assertEqual(n("if constexpr (A) {}\n", "LG07"), 0)

    def test_lg08(self):
        self.assertEqual(n("for (auto it = m.begin(); it != m.end(); ++it) f(it->first, it->second);\n", "LG08"), 1)

    def test_lg09(self):
        self.assertEqual(n("int a = (int)x;\nFoo* p = (Foo*)q;\n", "LG09"), 2)
        self.assertEqual(n("void f(int) override;\nint a = sizeof(int);\n(void)x;\nint b = static_cast<int>(x);\n"
                           "if (a) b();\nint c = foo(int) + 1;\n", "LG09"), 0)

    def test_lg10(self):
        self.assertEqual(n("left = std::min(left, x); top = std::min(top, y);\n", "LG10"), 0)
        self.assertEqual(n("right = std::max(right, x); bottom = std::max(bottom, y);\n", "LG10"), 0)
        self.assertEqual(n("x = max(lo, min(hi, x));\n", "LG10"), 1)
        self.assertEqual(n("if (v < lo) v = lo;\nif (v > hi) v = hi;\n", "LG10"), 1)
        self.assertEqual(n("x = std::clamp(x, lo, hi);\ny = max(a, b);\n", "LG10"), 0)
        # one-sided clamps (clang-tidy readability-use-std-min-max), body on the same line or the next
        self.assertEqual(n("if (v > hi) v = hi;\n", "LG10"), 1)
        self.assertEqual(n("if (lo > v)\n    v = lo;\n", "LG10"), 1)
        self.assertEqual(n("if (v > hi) v = other;\nif (w < 0) w = -w;\nv = std::max(v, lo);\n", "LG10"), 0)

    def test_lg09_functional(self):
        self.assertEqual(n("float a = float(x); size_t b = size_t(y);\n", "LG09"), 1)
        self.assertEqual(n("int a = static_cast<int>(x);\nstd::function<int(int)> f;\nint g = int();\n"
                           "operator int() const;\nint (*fp)(int);\nx.int_(1);\n", "LG09"), 0)
        self.assertEqual(n("foo(uint32_t(a) + 1);\n", "LG09"), 1)

    def test_lg11(self):
        self.assertEqual(n("CreateDirectoryA(p, 0);\n", "LG11"), 1)
        self.assertEqual(n('std::string p = dir + "\\\\" + name;\n', "LG11"), 1)
        self.assertEqual(n("auto p = std::filesystem::path(a) / b;\n", "LG11"), 0)

    def test_lg11_escape_sequences_are_not_paths(self):
        for src in (r'''strcat(ChunkDebugMsg, "\nCHUNK1\n");''',
                    r'''strcat( real, "\n" );''',
                    r'''seen += "\n" + k + "\n";''',
                    r'''j += "\"screen\":\"" + esc( screenName ) + "\"";''',
                    r'''if ( c == '"' || c == '\\' ) { o.push_back( '\\' ); o.push_back( c ); }''',
                    r'''case '\\': out += "\\\\"; break;''',
                    r'''if (c == '\\' && i + 1 < value.size()) { c = value[++i]; }''',
                    r'''if (src[i] == '\\' && i + 1 < src.size()) { out += src[++i]; continue; }'''):
            self.assertEqual(n(src + "\n", "LG11"), 0, src)

    def test_lg11_real_path_concatenations_still_hit(self):
        for src in (r'''std::replace(p.begin(), p.end(), '\\', '/');''',
                    r'''char* q = strrchr(p, '\\');''',
                    r'''path[i] = '\\';''',
                    r'''const char sep = '\\';''',
                    r'''std::string pattern = directory + "\\*.fit";''',
                    r'''files.push_back(directory + "\\" + findData.cFileName);''',
                    r'''if (a[a.size() - 1] == '/' || a[a.size() - 1] == '\\')''',
                    r'''std::string p = dir + "/" + name;''',
                    r'''std::string p = dir + "\\data\\" + name;''',
                    r'''strcat(buf, "\\");''',
                    r'''path += '\\';''',
                    r'''dir.push_back('\\');''',
                    r'''sprintf(b, "%s\\%s", d, n);''',
                    r'''if (a.back() == '/' || a.back() == '\\') a += '/';'''):
            self.assertEqual(n(src + "\n", "LG11"), 1, src)

    def test_lg12a_logging(self):
        self.assertEqual(n('printf("x");\nfprintf(f, "x");\nputs("x");\nOutputDebugStringA("x");\nSPEW(("a", "b"));\n', "LG12a"), 5)
        self.assertEqual(n('sprintf(buf, "%d", 1);\n', "LG12a"), 0)
        self.assertEqual(n("auto s = std::format(\"x\");\nlog.printf(1);\n", "LG12a"), 0)

    def test_lg12b_buffer_format(self):
        self.assertEqual(n('sprintf(buf, "%d", 1);\nsnprintf(b, 4, "x");\n_snprintf(b, 4, "x");\nvsprintf(b, f, ap);\n', "LG12b"), 4)
        self.assertEqual(n('printf("x");\nfprintf(f, "x");\n', "LG12b"), 0)
        self.assertEqual(n("auto s = std::format(\"x\");\n", "LG12b"), 0)

    def test_lg13(self):
        self.assertEqual(n("#define MAX_TEX 4096\n#define NAME \"x\"\n#define EMPTY\n#define F(x) (x)\n"
                           "#define FOO_H\n#define TYPE_ALIAS int\n", "LG13"), 2)

    def test_lg14(self):
        self.assertEqual(n("enum Mode { A, B };\nenum class M2 { A };\nenum Foo : int { X };\nenum Bar\n{\n  Y\n};\n", "LG14"), 3)
        self.assertEqual(n("enum Mode m;\n", "LG14"), 0)

    def test_lg15(self):
        self.assertEqual(n("std::auto_ptr<int> p;\nregister int i;\nvoid f() throw();\n", "LG15"), 3)

    def test_lg16(self):
        self.assertEqual(n("v = h[y*w+x];\nw = a[(z*h+y)*w+x];\nq = t[row * stride + col];\n", "LG16"), 3)
        self.assertEqual(n("v = h[i+1];\nv = a[2*3+1];\nv = a[i*2];\nint x = b*c+d;\n", "LG16"), 0)
        self.assertEqual(n("float** g = new float*[h];\n", "LG16"), 1)

    def test_lg17(self):
        self.assertEqual(n("void fill(float* p, size_t n);\nvoid g(int a, const Foo* items, int count);\n", "LG17"), 2)
        self.assertEqual(n("void f(void* p, size_t n);\nint x = a * b, n2 = 3;\nvoid h(const Foo& r, int n);\n"
                           "void k(float* p);\n", "LG17"), 0)

    def test_lg18(self):
        self.assertEqual(n("uint32_t b = *reinterpret_cast<uint32_t*>(&f);\nint c = *(DWORD*)&f;\n"
                           "memcpy(&u, &f, sizeof(float));\n", "LG18"), 3)
        self.assertEqual(n("union P { float f; uint32_t u; };\n", "LG18"), 1)
        self.assertEqual(n("union P { float f; double d; };\nauto b = std::bit_cast<uint32_t>(f);\n"
                           "auto* c = reinterpret_cast<Foo*>(p);\n", "LG18"), 0)

    def test_strip_keeps_lines(self):
        src = "/* a\nb */ int x = NULL; // NULL\n"
        self.assertEqual(hits(src).get("LG01"), [2])


class Check(unittest.TestCase):
    def test_tighten_never_moves_allowance_to_new_files(self):
        base = r.make_baseline({'old.cpp': {'LG01': [1, 2]}}, ['code'], {'code': 2})
        tightened = r.make_baseline({'old.cpp': {'LG01': [1]}, 'new.cpp': {'LG01': [1]}},
                                    ['code'], {'code': 3, 'newdir': 1}, previous=base)
        self.assertEqual(tightened['files']['new.cpp']['LG01'], 0)
        self.assertEqual(tightened['files']['old.cpp']['LG01'], 1)
        self.assertEqual(tightened['tracked']['LG19'], {'code': 2, 'newdir': 0})

    def _res(self, **kw):
        return {"code/a.cpp": {"LG01": list(range(1, kw.get("a", 1) + 1))},
                "mclib/b.cpp": {"LG01": [1]}}

    def test_pass_and_fail(self):
        base = {"head": "t", "counts": r.aggregate(self._res(a=2)), "files": r.per_file_counts(self._res(a=2))}
        out = io.StringIO()
        self.assertEqual(r.check(self._res(a=2), base, out=out), 0)       # equal
        self.assertEqual(r.check(self._res(a=1), base, out=out), 0)       # decreased
        out = io.StringIO()
        self.assertEqual(r.check(self._res(a=3), base, out=out), 1)       # increased
        self.assertIn("code/a.cpp", out.getvalue())
        self.assertIn("LG01", out.getvalue())

    def test_new_dir_counts_as_increase(self):
        base = {"head": "t", "counts": {"code": dict.fromkeys(r.IDS, 0)}, "files": {}}
        self.assertEqual(r.check({"code/a.cpp": {"LG02": [1]}}, base, out=io.StringIO()), 1)

    def test_total_strict_dir_warning_only(self):
        base = {"head": "t", "counts": {"code": {"LG01": 5}, "mclib": {"LG01": 1}}, "files": {}}
        moved = {"code/a.cpp": {"LG01": [1, 2]}, "mclib/b.cpp": {"LG01": [1, 2, 3, 4]}}   # 6 -> 6
        out = io.StringIO()
        self.assertEqual(r.check(moved, base, out=out), 0)
        self.assertIn("warn: mclib LG01", out.getvalue())
        grew = {"code/a.cpp": {"LG01": [1, 2, 3, 4, 5]}, "mclib/b.cpp": {"LG01": [1, 2]}}  # 7 > 6
        self.assertEqual(r.check(grew, base, out=io.StringIO()), 1)


class RawEnvReads(unittest.TestCase):
    """LG19: raw MC2_ environment reads (G1a of the typed gate registry)."""

    def test_literal_getenv_forms(self):
        self.assertEqual(n('const char* v = getenv("MC2_X");\n', "LG19"), 1)
        self.assertEqual(n('const char* v = std::getenv("MC2_X");\n', "LG19"), 1)
        self.assertEqual(n('const char* v = ::getenv("MC2_X");\n', "LG19"), 1)
        self.assertEqual(n('const wchar_t* v = _wgetenv(L"MC2_X");\n', "LG19"), 1)

    def test_non_literal_getenv_counts_but_other_literals_do_not(self):
        self.assertEqual(n("const char* v = getenv(name);\n", "LG19"), 1)
        self.assertEqual(n("const char* v = ::getenv(key.c_str());\n", "LG19"), 1)
        self.assertEqual(n('const char* v = getenv("PATH");\n', "LG19"), 0)
        self.assertEqual(n('const char* v = std::getenv("HOME");\n', "LG19"), 0)

    def test_windows_and_crt_variants(self):
        self.assertEqual(n('GetEnvironmentVariableA("MC2_X", buf, n);\n', "LG19"), 1)
        self.assertEqual(n('GetEnvironmentVariableW(L"MC2_X", buf, n);\n', "LG19"), 1)
        self.assertEqual(n('GetEnvironmentVariableA("TEMP", buf, n);\n', "LG19"), 0)
        self.assertEqual(n("_dupenv_s(&p, &len, name);\n", "LG19"), 1)
        self.assertEqual(n('getenv_s(&len, buf, n, "MC2_X");\n', "LG19"), 1)
        self.assertEqual(n("char** e = _environ;\n", "LG19"), 1)
        self.assertEqual(n("auto* b = GetEnvironmentStringsA();\n", "LG19"), 1)
        self.assertEqual(n('auto* v = SDL_getenv("MC2_X");\n', "LG19"), 1)

    def test_comments_and_string_text_do_not_count(self):
        self.assertEqual(n('// getenv("MC2_X") in a comment\n', "LG19"), 0)
        self.assertEqual(n('/* getenv("MC2_X") */ int a;\n', "LG19"), 0)
        self.assertEqual(n('puts("call getenv(\\"MC2_X\\") here");\n', "LG19"), 0)
        self.assertEqual(n("int my_getenv_wrapper = 1;\nobj.getenv(name);\n", "LG19"), 0)

    def test_two_calls_on_one_line_count_once(self):
        self.assertEqual(n('bool b = getenv("MC2_A") && getenv("MC2_B");\n', "LG19"), 1)

    def test_preprocessor_lines_do_not_count(self):
        self.assertEqual(n('#define READ(x) getenv("MC2_" x)\n', "LG19"), 0)

    def test_gate_module_is_exempt_by_path(self):
        self.assertEqual(n('const char* v = std::getenv("MC2_CONFIG_DUMP");\n', "LG19", "Gates/gate.cpp"), 0)
        self.assertEqual(n('const char* v = std::getenv("MC2_CONFIG_DUMP");\n', "LG19", "GameOS/gameos/x.cpp"), 1)

    def test_a_gate_read_through_the_registry_is_not_counted(self):
        self.assertEqual(n('bool b = gate::get<"MC2_X">();\n', "LG19"), 0)

    def test_strict_per_file_even_when_the_total_falls(self):
        # two files: a.cpp drops 3 -> 1, b.cpp rises 0 -> 1: the total falls (3 -> 2), the check must still fail.
        base = {"head": "t", "counts": {"code": {"LG19": 3}},
                "files": {"code/a.cpp": {"LG19": 3}}}
        res = {"code/a.cpp": {"LG19": [1]}, "code/b.cpp": {"LG19": [4]}}
        out = io.StringIO()
        self.assertEqual(r.check(res, base, out=out), 1)
        self.assertIn("code/b.cpp", out.getvalue())
        self.assertIn("drive-to-zero", out.getvalue())

    def test_a_file_the_baseline_does_not_know_must_have_none(self):
        base = {"head": "t", "counts": {"code": {"LG19": 0}}, "files": {}}
        self.assertEqual(r.check({"code/new.cpp": {"LG19": [1]}}, base, out=io.StringIO()), 1)
        self.assertEqual(r.check({"code/new.cpp": {"LG01": [1]}}, base, out=io.StringIO()), 1)  # LG01 is a total rise
        self.assertEqual(r.check({"code/new.cpp": {}}, base, out=io.StringIO()), 0)

    def test_equal_or_lower_per_file_passes(self):
        base = {"head": "t", "counts": {"code": {"LG19": 4}}, "files": {"code/a.cpp": {"LG19": 4}}}
        self.assertEqual(r.check({"code/a.cpp": {"LG19": [1, 2, 3, 4]}}, base, out=io.StringIO()), 0)
        self.assertEqual(r.check({"code/a.cpp": {"LG19": [1]}}, base, out=io.StringIO()), 0)

    def test_tracked_dirs_only_warn(self):
        base = {"head": "t", "counts": {}, "files": {}, "tracked": {"LG19": {"editor": 3}}}
        out = io.StringIO()
        self.assertEqual(r.check({}, base, out=out, tracked={"editor": 5}), 0)
        self.assertIn("editor LG19", out.getvalue())

    def test_tracked_counts_group_by_top_level_dir(self):
        res = {"editor/a.cpp": {"LG19": [1, 2]}, "gui/b.cpp": {"LG19": [3]}, "editor/c.cpp": {}}
        old = r.TRACKED_DIRS
        r.TRACKED_DIRS = ["editor", "gui", "Viewer"]
        try:
            self.assertEqual(r.tracked_counts(res), {"editor": 2, "gui": 1, "Viewer": 0})
        finally:
            r.TRACKED_DIRS = old

    def test_player_raw_reads_are_counted_other_tools_are_not(self):
        text = 'void f() { GetEnvironmentVariableA("MC2_IMPORTER_DIR", b, n); }'
        self.assertTrue(r._scan_item(("GuiRuntime/x.cpp", text.encode()))[1].get("LG19"))
        self.assertFalse(r._scan_item(("tools/other/x.cpp", text.encode()))[1].get("LG19"))

    def test_legacy_tool_dirs_are_strict_for_the_gate_idioms_only(self):
        for d in ("editor", "gui", "Viewer"):
            self.assertIn(d, r.DEFAULT_DIRS)
        text = 'void f() { NULL; getenv("MC2_X"); }'
        hits = r._scan_item(("editor/a.cpp", text.encode()))[1]
        self.assertEqual(set(hits) - {"LG19", "LG20"}, set())
        self.assertTrue(hits.get("LG19"))


def _git(cwd, *a):
    return console_child.run_console(subprocess.run, ["git", "-c", "user.email=t@t", "-c", "user.name=t"] + list(a), cwd=cwd,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=True)


class CommittedTree(unittest.TestCase):
    """Default scan reads HEAD; dirty edits only count with worktree, index with staged."""

    def test_modes(self):
        with tempfile.TemporaryDirectory() as td:
            _git(td, "init", "-q")
            os.makedirs(os.path.join(td, "code"))
            f = os.path.join(td, "code", "a.cpp")
            with open(f, "w") as fh:
                fh.write("int* p = NULL;\n")
            _git(td, "add", "code/a.cpp")
            _git(td, "commit", "-qm", "c")
            with open(f, "w") as fh:                       # dirty: 3 NULLs
                fh.write("int* p = NULL;\nint* q = NULL;\nint* s = NULL;\n")
            old = r.ROOT
            r.ROOT = td
            try:
                n_ = lambda src: len(r.scan_repo(["code"], 1, src)["code/a.cpp"].get("LG01", []))  # noqa: E731
                self.assertEqual(n_("head"), 1)
                self.assertEqual(n_("worktree"), 3)
                self.assertEqual(n_("staged"), 1)
                _git(td, "add", "code/a.cpp")
                self.assertEqual(n_("staged"), 3)
                self.assertEqual(n_("head"), 1)
            finally:
                r.ROOT = old


class BranchLines(unittest.TestCase):
    """12-21 lane 909: terrain-cliff-displacement-s1 (a5b7b498d4) put 3 LG05 sites into vulkan_terrain_island_island.cpp (7 on main, 10 there), and the
    refusal named code/mp_ui_guards.h, code/warrior_combat.cpp and mclib/csvfile.cpp, where only the older baseline differs."""
    ISLAND, GUARDS = "GameOS/gameos/vulkan_terrain_island_island.cpp", "code/mp_ui_guards.h"
    SITE = "void* find%d(int k) { if (!k) return nullptr; return tab[k]; }\n"

    def setUp(self):
        td = tempfile.TemporaryDirectory()
        self.addCleanup(td.cleanup)
        self.td, old = td.name, r.ROOT
        r.ROOT = self.td
        self.addCleanup(setattr, r, "ROOT", old)
        _git(self.td, "init", "-q", "-b", "main")
        self.write(self.ISLAND, 7)
        self.write(self.GUARDS, 2)
        self.write("mclib/csvfile.cpp", 3)
        self.commit()
        _git(self.td, "update-ref", "refs/remotes/origin/main", "HEAD")
        self.main = self.head()
        _git(self.td, "checkout", "-qb", "claude/lane")
        res = r.scan_repo(["GameOS", "code", "mclib"], 1)
        self.base = r.make_baseline(res, ["GameOS", "code", "mclib"])
        self.base["files"][self.GUARDS]["LG05"] = 1                         # main moved a site here since the baseline was written
        self.base["counts"]["code"]["LG05"] -= 1
        self.base["counts"]["mclib"]["LG05"] += 1

    def write(self, rel, sites, more=""):
        f = os.path.join(self.td, rel)
        os.makedirs(os.path.dirname(f), exist_ok=True)
        with open(f, "w", newline="\n") as fh:
            fh.write("float x;\n" + "".join(self.SITE % n for n in range(sites)) + more)
        _git(self.td, "add", rel)

    def commit(self):
        _git(self.td, "commit", "-qm", "c")

    def head(self):
        return r._git(["rev-parse", "HEAD"]).decode().strip()

    def check(self, source="head", ref="origin/main"):
        out = io.StringIO()
        rc = r.check(r.scan_repo(self.base["dirs"], 1, source), self.base, out=out, diff=lambda: r.branch_diff(source, ref))
        return rc, out.getvalue()

    def test_the_refusal_names_the_added_lines_and_no_innocent_file(self):
        self.write(self.ISLAND, 10, "--- not a header\n+++ nor this\n")
        self.commit()
        rc, out = self.check()
        self.assertEqual(rc, 1)
        self.assertIn("LG05 total: 12 -> 15 (+3)", out)
        self.assertIn("this branch added 3 LG05 site(s) (merge base %s)" % self.main[:10], out)
        self.assertIn("%s: 7 -> 10" % self.ISLAND, out)
        self.assertEqual([n for n in range(1, 13) if "%s:%d\n" % (self.ISLAND, n) in out], [9, 10, 11])
        self.assertNotIn(self.GUARDS, out)
        self.assertNotIn("csvfile", out)

    def test_every_source_and_a_new_or_moved_file(self):
        _git(self.td, "mv", "mclib/csvfile.cpp", "mclib/csv.cpp")
        self.write("code/new.cpp", 2)
        for source in ("staged", "worktree"):
            rc, out = self.check(source)
            self.assertEqual(rc, 1)
            self.assertIn("code/new.cpp: 0 -> 2", out)
            self.assertIn("code/new.cpp:3\n", out)
            self.assertNotIn("csv", out)

    def test_a_branch_that_adds_none_keeps_the_old_text(self):
        """lane_precheck.base_rot compares this output with main's own: a sentence more and an inherited red would be the lane's."""
        self.base["counts"]["GameOS"]["LG05"] = 6                           # main itself is over
        with_diff, without = self.check()[1], io.StringIO()
        r.check(r.scan_repo(self.base["dirs"], 1), self.base, out=without)
        self.assertEqual(with_diff, without.getvalue())
        self.write("mclib/csvfile.cpp", 0)                                   # and moving code is not adding
        self.write("code/moved.cpp", 3)
        self.commit()
        self.assertNotIn("this branch added", self.check()[1])

    def test_no_main_ref_falls_back(self):
        self.write(self.ISLAND, 10)
        self.commit()
        rc, out = self.check(ref="origin/nowhere")
        self.assertEqual(rc, 1)
        self.assertNotIn("this branch added", out)
        self.assertIn(self.ISLAND, out)

    def test_the_limits_do_not_depend_on_the_branch(self):
        self.write(self.ISLAND, 9)
        self.write("mclib/csvfile.cpp", 1)                                   # +2 -2: the total did not rise
        self.commit()
        self.assertEqual(self.check()[0], 0)

    def test_a_strict_file_rise_names_the_added_read(self):
        self.write("code/gates.cpp", 0, 'auto a = getenv("MC2_OLD");\n')
        self.commit()
        _git(self.td, "update-ref", "refs/remotes/origin/main", "HEAD")
        self.base = r.make_baseline(r.scan_repo(self.base["dirs"], 1), self.base["dirs"])
        self.write("code/gates.cpp", 0, 'auto b = getenv("MC2_NEW");\nauto a = getenv("MC2_OLD");\n')
        self.commit()
        rc, out = self.check()
        self.assertEqual(rc, 1)
        self.assertIn("LG19 code/gates.cpp: 1 -> 2", out)
        self.assertIn("code/gates.cpp:2\n", out)
        self.assertNotIn("code/gates.cpp:3\n", out)

    def test_native_calls_name_their_lines(self):
        self.write("code/input.cpp", 0, "void f() { SetCursorPos(1, 2); ClipCursor(0); }\n")
        self.commit()
        out, old = io.StringIO(), (sys.stdout, r.WIN32_BASE)
        sys.stdout, r.WIN32_BASE = out, self.main
        try:
            rc = r.check_win32("head")
        finally:
            sys.stdout, r.WIN32_BASE = old
        self.assertEqual(rc, 1)
        self.assertIn("this branch added 2 win32 site(s)", out.getvalue())
        self.assertIn("      code/input.cpp:2\n", out.getvalue())


if __name__ == "__main__":
    unittest.main()


class NameLiterals(unittest.TestCase):
    """LG20: every "MC2_X" literal that is not a typed reader's name (companion of LG19)."""

    def test_helper_call_reads_count(self):
        self.assertEqual(n('bool b = subGate("MC2_VK_X");\n', "LG20"), 1)
        self.assertEqual(n('bool b = envFlag("MC2_X", false);\n', "LG20"), 1)
        self.assertEqual(n('const char* v = getenv("MC2_X");\n', "LG20"), 1)

    def test_define_lines_count(self):
        self.assertEqual(n('#define GATE_NAME "MC2_X"\n', "LG20"), 1)

    def test_typed_readers_do_not_count(self):
        self.assertEqual(n('auto key = gate::name<"MC2_RENDER_SCALE">();\n', "LG20"), 0)
        self.assertEqual(n('auto key = name<"MC2_RENDER_SCALE">();\n', "LG20"), 1)
        self.assertEqual(n('bool b = gate::get<"MC2_X">();\n', "LG20"), 0)
        self.assertEqual(n('bool b = mc2::gate::get<"MC2_X", Rule::Presence>();\n', "LG20"), 0)
        self.assertEqual(n('auto s = gate::str<"MC2_LOG">(); bool a = gate::isSet<"MC2_Y">();\n', "LG20"), 0)
        self.assertEqual(n('bool a = gate::is<"MC2_CONFIG_DUMP", "all">();\n', "LG20"), 0)
        self.assertEqual(n('auto t = gate::state<"MC2_Z">();\n', "LG20"), 0)

    def test_typed_overrides_do_not_hide_untyped_setters(self):
        self.assertEqual(n('mc2::gate::ScopedOverride<"MC2_X"> on{"1"};\n', "LG20"), 0)
        self.assertEqual(n('gate::ScopedOverride<"MC2_X"> off{"0"};\n', "LG20"), 0)
        self.assertEqual(n('ContractEnvironment on{"MC2_X", "1"};\n', "LG20"), 1)
        self.assertEqual(n('gate::ScopedEnv on{"MC2_X", "1"};\n', "LG20"), 1)
        self.assertEqual(n('mc2::gate::ScopedOverride<"MC2_X"> on{"1"}; setenv("MC2_Y", "0");\n', "LG20"), 1)

    def test_two_literals_on_one_line_count_once(self):
        self.assertEqual(n('a = f("MC2_A") && f("MC2_B");\n', "LG20"), 1)

    def test_non_gate_strings_and_comments_do_not_count(self):
        self.assertEqual(n('puts("MC2 is a game");\n', "LG20"), 0)
        self.assertEqual(n('// getenv("MC2_X")\nint a;\n', "LG20"), 0)
        self.assertEqual(n('const char* s = "prefix MC2_X suffix";\n', "LG20"), 0)   # not a whole-literal name

    def test_gate_module_and_its_unit_test_are_exempt(self):
        self.assertEqual(n('_putenv_s("MC2_UNITTEST_INT", "1");\n', "LG20", "tests/unit/test_gate.cpp"), 0)
        self.assertEqual(n('x("MC2_A");\n', "LG20", "Gates/gate.cpp"), 0)
        self.assertEqual(n('x("MC2_A");\n', "LG20", "tests/unit/test_other.cpp"), 1)

    def test_tools_and_tests_dirs_keep_only_lg20(self):
        _, hits = r._scan_item(("tools/x/h.cpp", b'NULL; char* p = (char*)q; bool b = f("MC2_X");\n'))
        self.assertEqual(set(hits), {"LG20"})
        _, hits = r._scan_item(("code/x.cpp", b'void* p = NULL; bool b = f("MC2_X");\n'))
        self.assertIn("LG01", hits)

    def test_strict_per_file(self):
        base = {"head": "t", "counts": {"tools": {"LG20": 2}}, "files": {"tools/a.cpp": {"LG20": 2}}}
        res = {"tools/a.cpp": {"LG20": [1]}, "tools/b.cpp": {"LG20": [3]}}   # a drops, b is new: fails per file
        self.assertEqual(r.check(res, base, out=io.StringIO()), 1)
        self.assertEqual(r.check({"tools/a.cpp": {"LG20": [1, 2]}}, base, out=io.StringIO()), 0)

class Win32Seam(unittest.TestCase):
    def test_native_services_only_count_outside_backend_and_shim(self):
        text = b'#include <windows.h>\nHWND window; SetThreadPriority(thread, 0);\n// CreateProcessW()\nconst char* text = "MiniDumpWriteDump";\n'
        blobs = {p: text for p in ("code/service.cpp", "Platform/win32/System.cpp", "GameOS/include/platform_windows.h", "GameOS/src/platform_winbase.cpp")}
        self.assertEqual(r.win32_counts(blobs), {"code/service.cpp": 3})
    def test_platform_frontend_is_not_exempt(self):
        self.assertEqual(r.win32_counts({"Platform/Clock.hpp": b"QueryPerformanceCounter(&counter);"}), {"Platform/Clock.hpp": 1})

    def test_window_and_cursor_calls_cannot_escape_backend(self):
        text = b"GetClientRect(w, &r); ClipCursor(&r); SetCursorPos(1, 2); GetAsyncKeyState(0);\n"
        self.assertEqual(r.win32_counts({"Platform/Window.cpp": text}), {"Platform/Window.cpp": 4})
        self.assertEqual(r.win32_counts({"Platform/win32/Window.cpp": text}), {})
        self.assertEqual(r.win32_counts({"code/input.cpp": b'// ClipCursor(0)\nconst char* name = "GetClientRect";'}), {})
