#!/usr/bin/env python3
"""Build/run doctest, the engine-linked order seam and Python contracts.

--only/--asan restrict runs to standalone doctests; --unit-only skips Python.
--only takes a migrated contract name (runs name/*) or any doctest case name/wildcard from tests/unit.
The engine-linked authored-order seam (a whole second engine build) runs only with --seam.
--unit is compatibility syntax. RelWithDebInfo retains release fatal-path checks.
--compile-cache builds both trees (build-cc-tests, build-cc-order-seam) with Ninja through the shared sccache instead of the
VS-generator trees; tools/build_all_targets.py passes it by default.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import fnmatch
import json
import os
from pathlib import Path
import re
import shutil
import contextlib
import subprocess
import sys
import tempfile
import time

REPO_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO_ROOT / "scripts"))
import console_child
import deps_guard
import object_sources
from proc import kill_tree as _kill_tree
import build_tokens
import configure_ninja as cn
from ninja_build import TreeLock
sys.path.insert(0, str(REPO_ROOT / "cmake"))
import build_driver as bd

# This migration index preserves named selection and coverage of the active contracts.
REGISTERED_HARNESSES = [
    "contract_smoke_harness",
    "shader_contract_harness",
    "render_state_contract_harness",
    "objmgr_contract_harness",
    "ibl_registry_contract_harness",
    "render_pass_table_harness",
    "logistics_csv_harness",
    "camera_frustum_harness",
    "mech_texname_harness",
    "icon_atlas_harness",
    "timing_math_harness",
    "job_system_harness",
    "terrain_daylight_harness",
    "object_light_row_harness",
]
PY_HARNESSES = [
    "tools/deploy_asset_contract_harness/deploy_asset_contract_harness.py",
    "tools/mech_glb_pack_contract_harness/mech_glb_pack_contract_harness.py",
    "tools/shader_variant_matrix_harness/shader_variant_matrix_harness.py",
]
_VS_CMAKE = ("C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/"
             "Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe")


def doctest_case_names():
    """Test case names declared in tests/unit/test_*.cpp (a source scan; no build needed)."""
    pattern = re.compile(r'\bTEST_CASE(?:_FIXTURE)?\s*\(\s*(?:\w+\s*,\s*)?"([^"]+)"')
    names = set()
    for path in (REPO_ROOT / "tests/unit").glob("test_*.cpp"):
        names.update(pattern.findall(path.read_text(encoding="utf-8", errors="replace")))
    return names


def case_owner(only):
    """tests/unit source file(s) declaring a case matching any --only item (names the target that should own it)."""
    pattern = re.compile(r'\bTEST_CASE(?:_FIXTURE)?\s*\(\s*(?:\w+\s*,\s*)?"([^"]+)"')
    hits = set()
    for path in (REPO_ROOT / "tests/unit").glob("test_*.cpp"):
        names = pattern.findall(path.read_text(encoding="utf-8", errors="replace"))
        if any(fnmatch.filter(names, item + "/*" if item in REGISTERED_HARNESSES else item) for item in only):
            hits.add(path.relative_to(REPO_ROOT).as_posix())
    return sorted(hits)


def matched_case_count(exe, filt, env):
    """Cases the built mc2_tests binary would run for filt (doctest --count), or None when the output is unreadable."""
    try:
        proc = subprocess.Popen([str(exe), "--count", "--test-case=" + filt], cwd=REPO_ROOT, env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace",
                                **console_child.child_kwargs(redirected=True))
        out = proc.communicate(timeout=120)[0]
    except (OSError, subprocess.SubprocessError):
        return None
    m = re.search(r"passing the current filters:\s*(\d+)", out)
    return int(m.group(1)) if m else None


def test_case_filter(only):
    """--test-case value for --only: a registered contract name selects name/*, anything else is a doctest case name or wildcard."""
    return ",".join(name + "/*" if name in REGISTERED_HARNESSES else name for name in only)


def unit_file_cases(item):
    """Case names declared in tests/unit/<item>[.cpp] when item names a test FILE (not a registered contract); None otherwise."""
    stem = item[:-4] if item.endswith(".cpp") else item
    path = REPO_ROOT / "tests/unit" / (stem + ".cpp")
    if item in REGISTERED_HARNESSES or not path.is_file():
        return None
    pattern = re.compile(r'\bTEST_CASE(?:_FIXTURE)?\s*\(\s*(?:\w+\s*,\s*)?"([^"]+)"')
    return pattern.findall(path.read_text(encoding="utf-8", errors="replace"))


def expand_file_selection(only):
    """--only items that name a tests/unit file (test_vk_rt_scene) become that file's TEST_CASE names (commas wildcarded);
    a file with no cases exits listing the available file names."""
    out = []
    for item in only:
        cases = unit_file_cases(item)
        if cases is None:
            out.append(item)
        elif cases:
            print(f"[contracts] --only {item}: tests/unit file, running its {len(cases)} case(s)")
            out += [c.replace(",", "*") for c in cases]
        else:
            sys.exit(f"--only {item}: tests/unit/{item}.cpp declares no TEST_CASE; files: "
                     + ", ".join(sorted(p.stem for p in (REPO_ROOT / "tests/unit").glob("test_*.cpp"))))
    return out


def unknown_selection(only):
    """Selections that match no registered contract and no doctest case in the sources."""
    names = None
    unknown = []
    for item in only:
        if item in REGISTERED_HARNESSES:
            continue
        names = doctest_case_names() if names is None else names
        if not fnmatch.filter(names, item):
            unknown.append(item)
    return unknown


def cmake_exe():
    return _VS_CMAKE if os.path.isfile(_VS_CMAKE) else "cmake"


def cached_configure(src, bdir, extra=()):
    """(cmake configure command, env) for a Ninja tree behind the shared compile cache."""
    from provision_deps import provision
    provision()
    flags, env = cn.cache_cmake_args(str(REPO_ROOT))
    return [cmake_exe(), "-S", Path(src).as_posix(), "-B", Path(bdir).as_posix(), "-G", "Ninja",
            f"-DCMAKE_MAKE_PROGRAM={cn.NINJA}", "-DCMAKE_BUILD_TYPE=RelWithDebInfo", *flags, *extra], env


UNIT_RUN_TIMEOUT_S = 900  # a hung doctest exit once held the MSVC pdb for 80 min
TREE_LOCK_WAIT_S = 3000   # the other holder may be a lane's unit row beside its contracts row: 4 of 423 took over 1800 s, longest 2820 (12-20..22)


_TOOLCHAIN_KEYS = re.compile(r"^(?:CMAKE_TOOLCHAIN_FILE|Z_VCPKG_ROOT_DIR|_VCPKG_INSTALLED_DIR):[A-Z]+=(.+)$", re.M)


def drop_stale_toolchain_cache(bdir):
    """A cache whose toolchain/vcpkg path no longer exists (12-16: G: died, deps moved) can only fail: CMake re-includes the dead
    toolchain from CMakeFiles/<ver>/CMakeSystem.cmake on every regeneration. Drop the cache so the next configure starts fresh."""
    cache_file = bdir / "CMakeCache.txt"
    try:
        cache = cache_file.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return False
    dead = [p.strip() for p in _TOOLCHAIN_KEYS.findall(cache) if p.strip() and not Path(p.strip()).exists()]
    if not dead:
        return False
    print(f"[contracts] {bdir.name}: cache names a missing toolchain path ({dead[0]}); reconfiguring fresh", flush=True)
    cache_file.unlink(missing_ok=True)
    shutil.rmtree(bdir / "CMakeFiles", ignore_errors=True)
    (bdir / "mc2_unit_configure.json").unlink(missing_ok=True)
    return True


def prepare_unit_tree(bdir, configure):
    """Reuse configure arguments; CMake's build system tracks source/include changes."""
    receipt = bdir / "mc2_unit_configure.json"
    signature = json.dumps(configure)
    drop_stale_toolchain_cache(bdir)
    deps_guard.drop_dead_drive_state(bdir)
    object_sources.guard_before(bdir, REPO_ROOT)
    configured = ((bdir / "CMakeCache.txt").is_file() and receipt.is_file()
                  and receipt.read_text(encoding="utf-8") == signature)
    if configured:
        cache = (bdir / "CMakeCache.txt").read_text(encoding="utf-8")
        home = re.search(r"^CMAKE_HOME_DIRECTORY:INTERNAL=(.+)$", cache, re.M)
        source = configure[configure.index("-S") + 1] if "-S" in configure else None
        configured = bool(home and source and Path(home[1]).resolve() == Path(source).resolve())
    return configured, receipt, signature


def print_failed_cases(log_path):
    """Echo the failing doctest cases (file:line + TEST CASE name) and the summary from a captured run.

    doctest prints a case header for any case that logs a MESSAGE, and a should_fail negative control prints its
    ERROR lines yet counts as passed (its failed assertions still show in the summary), so only a case with an
    ERROR line that is not a declared should_fail control is listed as failing."""
    try:
        lines = Path(log_path).read_text(errors="replace").splitlines()
    except OSError:
        return
    expected = set()
    for src in (REPO_ROOT / "tests" / "unit").glob("*.cpp"):
        expected.update(re.findall(r'TEST_CASE\("([^"]+)"\s*\*\s*doctest::should_fail', src.read_text(errors="replace")))
    # A death test announces `EXPECTED-ABORT <case>` before aborting by design (test_job_system_harness.cpp); its CRASHED case is not a red.
    expected.update(ln.split(None, 1)[1].strip() for ln in lines if ln.startswith("EXPECTED-ABORT ") and len(ln.split(None, 1)) == 2)
    print("---- failing doctest cases (file:line, name) ----")
    for i, ln in enumerate(lines):
        if not ln.startswith("TEST CASE:"):
            continue
        name = ln[len("TEST CASE:"):].strip()
        end = next((j for j in range(i + 1, len(lines)) if lines[j].startswith("=====")), len(lines))
        if name in expected or not any("ERROR" in x for x in lines[i + 1:end]):
            continue
        print((lines[i - 1] + "  " if i else "") + ln)
    print("\n".join(ln for ln in lines if ln.startswith("[doctest]")))


def run_with_tree_timeout(command, cwd, env, timeout, log_path=None, echo=True):
    """Run command; return its rc, or None after killing its whole process tree on timeout.

    log_path: capture the child's output there (echoed afterwards unless echo=False) so the caller can summarise failures."""
    extra = {} if os.name == "nt" else {"start_new_session": True}
    if log_path:
        out = open(log_path, "w", encoding="utf-8", errors="replace")
        extra.update(stdout=out, stderr=subprocess.STDOUT)
    proc = subprocess.Popen(command, cwd=cwd, env=env, **console_child.child_kwargs(redirected=bool(log_path), **extra))
    try:
        rc = proc.wait(timeout=timeout)
        if log_path:
            out.close()
        if log_path and echo:
            print(Path(log_path).read_text(errors="replace"), end="")
        return rc
    except subprocess.TimeoutExpired:
        _kill_tree(proc.pid)
        proc.wait()
        if log_path:
            out.close()
        return None


# Header-only cases verified against the shared tier. Configure both targets
# together so switching between them and the full suite keeps the same receipt.
STANDALONE_UNITS = ("test_missile_model_core.cpp", "test_vk_rt_scene.cpp")


def build_and_run_unit_tests(config, run, asan=False, only=None, preset=None,
                             keep_going=False, log_dir=None, jobs=None, cache=False, build_root=None, full_program=False):
    started = time.monotonic()
    timings = {}
    tree = "build64-tests-asan" if asan else "build64-tests"
    bdir = Path(build_root or REPO_ROOT) / (("build-cc-" + tree.removeprefix("build64-")) if cache else bd.tree_name(tree, preset))
    cm = cmake_exe()
    cache_env = None
    target = "mc2_tests_selected" if only else "mc2_tests"
    sources = [Path(owner).name for owner in case_owner(only)] if only else []
    if only and not sources:
        return False, "selection has no unit source owners"
    if full_program:   # the program, configuration and tree of the full unit run: no program of its own to build
        target, sources = "mc2_tests", []
    if cache:
        cfg, cache_env = cached_configure(REPO_ROOT / "tests/unit", bdir, ["-DMC2_ASAN=" + ("ON" if asan else "OFF")])
        if not asan:
            cfg.append("-DMC2_UNIT_STANDALONE=" + ";".join(STANDALONE_UNITS))
            if len(sources) == 1 and sources[0] in STANDALONE_UNITS:
                target = "mc2_" + Path(sources[0]).stem
                sources = []
        commands = [cfg, bd.build_args(cm, bdir, config, [target], jobs or "2", "ninja", keep_going)]
    else:
        commands = [
            [cm] + bd.configure_args(REPO_ROOT, REPO_ROOT / "tests/unit", bdir, preset) +
            ["-DMC2_ASAN=" + ("ON" if asan else "OFF")],
            bd.build_args(cm, bdir, config, [target], jobs, preset, keep_going),
        ]
    commands[0].append("-DMC2_UNIT_ONLY_SOURCES=" + ";".join(sources))
    # One configure+build per tree: merge_gate overlaps the contracts board (audio_music_stream builds mc2_tests with --only)
    # with the harnesses step, and two MSBuilds in one tree fail on the shared PDB (C1041, W138 laptop gate).
    lock = TreeLock(str(bdir.parent), bdir.name)
    with build_tokens.register_demand(tree=str(bdir)):   # "waits its turn" for row_watchdog: contracts' audio row waits here while unit builds
        locked = lock.acquire(TREE_LOCK_WAIT_S)
    if not locked:
        return False, f"build failed:\nanother build held {bdir.name} for {TREE_LOCK_WAIT_S}s ({lock.holder()})"
    try:
        configured, receipt, signature = prepare_unit_tree(bdir, commands[0])
        if configured and preset:
            try:
                bd.verify_compiler(bdir, preset)
            except RuntimeError as exc:
                return False, str(exc)
        if configured:
            commands[0] = None
        else:
            receipt.unlink(missing_ok=True)
        built = _configure_and_build(commands, cache, preset, log_dir, jobs, keep_going, cache_env, only, timings, bdir)
        if not built and not configured and (bdir / "CMakeCache.txt").is_file():
            receipt.write_text(signature, encoding="utf-8")
        if built:
            return False, built
        if not run:
            return True, f"built in {time.monotonic() - started:.0f}s"
        # Hold the tree lock through counting and execution: a concurrent selection in the
        # same tree would otherwise relink mc2_tests_selected under this run (Astra 1115 P2).
        return _run_unit_exe(bdir, config, preset, only, asan, started, target)
    finally:
        lock.close()


def _configure_and_build(commands, cache, preset, log_dir, jobs, keep_going, cache_env, only, timings, bdir):
    """Run configure then build; None on success, else the "<stage> failed:" detail."""
    for stage, command in zip(("configure", "build"), commands):
        if command is None:
            if only:
                print("[contracts] configure reused (build system tracks inputs)")
            continue
        phase_started = time.monotonic()
        with (build_tokens.pooled_command(command, label="mc2_tests") if stage == "build" else contextlib.nullcontext(command)) as command:
            if cache or preset or log_dir is not None or jobs or keep_going:
                rc, output = bd.run(command, REPO_ROOT, "mc2_tests", stage, log_dir,
                                    vcvars=bool(preset) or cache, capture=True, env=cache_env)
            else:
                result = subprocess.run(command, capture_output=True, text=True, cwd=REPO_ROOT,
                                        **console_child.child_kwargs(redirected=True))
                rc, output = result.returncode, result.stdout + result.stderr
        timings[stage] = time.monotonic() - phase_started
        if only:
            print(f"[contracts] {stage} seconds={timings[stage]:.3f}")
        if rc:
            lines = output.strip().splitlines()
            errors = [line for line in lines if " error " in line or "fatal error" in line]
            detail = "\n".join(errors + lines[-12:])
            return f"{stage} failed:\n{detail}"
        if stage == "configure" and preset:
            try:
                bd.verify_compiler(bdir, preset)
            except RuntimeError as exc:
                return str(exc)
    return None


def install_data_with_glbs(environ=None):
    """A data root whose tgl/ carries the model .glb files the package-chassis scan reads (FXTEST_INSTALL_DATA), or None.
    The published v0.4 install and the laptop's C:/mc2gate/install hold *.package.json but no .glb (they are not in the deploy
    manifest); the lean seed keeps them. An explicit FXTEST_INSTALL_DATA wins; the nightly otherwise looks in the gate's E root
    (MC2_GATE_EROOT on the laptop, E: on the PC)."""
    environ = os.environ if environ is None else environ
    if environ.get("FXTEST_INSTALL_DATA"):
        return None
    roots = []
    if environ.get("MC2_GATE_EROOT"):
        roots.append(Path(environ["MC2_GATE_EROOT"]) / "mc2-installs/_lean-seed/data")
    roots += [Path("E:/mc2-installs/_lean-seed/data"), Path("D:/mc2-installs/_lean-seed/data")]  # drive-path: ok (PC lean-seed roots, nightly only)
    for root in roots:
        try:
            if next((root / "tgl").glob("*.glb"), None):
                return str(root)
        except OSError:
            continue
    return None


# The full unit run was one process of 60-100 s (12-22: 322 runs a day). doctest runs its cases in a fixed order and can run a range of
# them (--first/--last), so the same list is cut into ranges that run side by side; the CPU time stays the same (59 s against 60 s).
# The nightly and the asan run stay one process: only that shows a case that harms a later one far away in the list.
UNIT_PARTS = 24
UNIT_PARTS_AT_ONCE = 4


def unit_cases(command, env):
    """The names of the cases `command` would run, in its order. [] when the list cannot be read: run the program whole."""
    try:
        proc = subprocess.run([*command, "--list-test-cases"], cwd=REPO_ROOT, env=env, capture_output=True, text=True,
                              encoding="utf-8", errors="replace", timeout=120, **console_child.child_kwargs(redirected=True))
    except (OSError, subprocess.SubprocessError):
        return []
    found = re.search(r"passing the current filters:\s*(\d+)", proc.stdout or "")
    count = int(found.group(1)) if found else 0
    names = [line for line in (proc.stdout or "").split("\n") if line and not line.startswith(("[doctest]", "====="))]
    return names if proc.returncode == 0 and len(names) == count else []


def unit_parts(names):
    """[(first, last)] ranges, 1-based, that together are every case in `names`; the last one is open (None), so no case can fall off the
    end. A case named */sweep* computes for seconds and is a range of its own."""
    count = len(names)
    firsts = {1 + i * count // UNIT_PARTS for i in range(UNIT_PARTS)}
    firsts |= {n + after for n, name in enumerate(names, 1) if "/sweep" in name for after in (0, 1)}
    firsts = sorted(f for f in firsts if f <= count)
    return [(first, after - 1) for first, after in zip(firsts, firsts[1:])] + [(firsts[-1], None)] if firsts else []


def range_gap(log, ran, listed):
    """(cases of `listed` that ran, what is missing for a pass or ""). Exit code 0 alone is no pass: the log must be there and end with
    doctest's summary, and the program's own record (--cases-ran, tests/unit/test_main.cpp) must hold exactly the listed cases, in order."""
    try:
        *cases, end = ran.read_text(encoding="utf-8", errors="replace").removesuffix("\n").split("\n")
    except OSError:
        return 0, "no record of the cases that ran"
    if not end.startswith("end "):
        cases, end = [*cases, end] if end else cases, ""
    if cases != listed:
        at = next((i for i, pair in enumerate(zip(cases, listed)) if pair[0] != pair[1]), min(len(cases), len(listed)))
        what = f"'{listed[at]}' did not run" if at < len(listed) else f"'{cases[at]}' is not in the list"
        return sum(a == b for a, b in zip(cases, listed)), f"{len(cases)} cases ran, {len(listed)} are listed; {what}"
    if end != "end 0":
        return len(cases), "the program did not reach its end"
    try:
        text = log.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return len(cases), "no log"
    if not re.search(r"^\[doctest\] Status: SUCCESS!\s*\Z", text[-4000:], re.M):
        return len(cases), "the log does not end with the summary of the test program"
    return len(cases), ""


def run_unit_parts(command, env, names, folder=REPO_ROOT / ".scratch"):
    """Run every range of the cases `names`, UNIT_PARTS_AT_ONCE at a time, each with a temp folder and a working folder of its own (many
    cases use fixed file names there). The working folders stand in `folder`, inside the repo wherever the build is: a case that walks up still finds it;
    one that wants a file of it by a plain relative path does not, and has to use MC2_REPO_ROOT. Prints the outputs in the order of the cases. -> 0 when every listed case ran and passed (range_gap), None when a range
    timed out, else the first bad exit code, 1 for a range that ended with 0 without having shown all its cases."""
    parts = unit_parts(names)
    folder.mkdir(exist_ok=True)
    home, work = Path(tempfile.mkdtemp(prefix="mc2-unit-")), Path(tempfile.mkdtemp(prefix="unit-ranges-", dir=folder))

    def run(part):
        first, last = part
        temp = home / str(first)
        temp.mkdir()
        (work / str(first)).mkdir()
        log, began = home / f"{first}.log", time.monotonic()
        ran = home / f"{first}.ran"
        rc = run_with_tree_timeout([*command, f"--cases-ran={ran}", f"--first={first}", *([f"--last={last}"] if last else [])], work / str(first),
                                   {**env, "TEMP": str(temp), "TMP": str(temp), "TMPDIR": str(temp)}, UNIT_RUN_TIMEOUT_S, log_path=log, echo=False)
        count, gap = range_gap(log, ran, names[first - 1:last])
        return (1 if rc == 0 and gap else rc), log, time.monotonic() - began, count, gap if rc == 0 else ""

    try:
        with ThreadPoolExecutor(UNIT_PARTS_AT_ONCE) as pool:
            done = list(pool.map(run, parts))
        for (first, last), (rc, log, _, _, gap) in zip(parts, done):
            print(log.read_text(encoding="utf-8", errors="replace") if log.is_file() else "", end="")
            if rc != 0:
                print(f"[contracts] mc2_tests cases {first}..{last or 'end'}: " + ("TIMED OUT" if rc is None else f"INCOMPLETE: {gap}" if gap else f"rc={rc}"))
                print_failed_cases(log)
        bad = [rc for rc, *_ in done if rc != 0]
        print(f"[contracts] mc2_tests: {sum(d[3] for d in done)} of {len(names)} listed cases ran, in {len(parts)} ranges, "
              f"{UNIT_PARTS_AT_ONCE} at a time, {len(bad)} red; longest range {max(d[2] for d in done):.0f}s")
        return None if None in bad else bad[0] if bad else 0
    finally:
        shutil.rmtree(home, ignore_errors=True)
        shutil.rmtree(work, ignore_errors=True)


def _run_unit_exe(bdir, config, preset, only, asan, started, target="mc2_tests"):
    suffix = ".exe" if os.name == "nt" else ""
    exe = bdir / config / (target + suffix)
    if not exe.is_file():
        exe = bdir / (target + suffix)
    if preset and not exe.is_file():
        return False, f"requested compiler binary missing in {bdir}"
    command = [str(exe), "--no-breaks"]
    # Tests own their MC2_* settings, including strict-config fault injection.
    # Ambient launcher/player options can otherwise terminate the suite with 78.
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("MC2_")}
    glb_root = install_data_with_glbs()
    if glb_root:
        env["FXTEST_INSTALL_DATA"] = glb_root
    if not only and os.environ.get("MC2_GATE_NIGHTLY") != "1":
        command += ["--test-case-exclude=vfx_frozen/*,fx_playback/*oracle*,vfx_oracle/*,package chassis:*,present mailbox stress:*"]
    if only:
        command += ["--test-case=" + test_case_filter(only)]
        count = matched_case_count(exe, test_case_filter(only), env)
        if count is None:
            return False, f"could not count selected doctest cases in {exe.name}"
        if count == 0:
            owners = case_owner(only)
            return False, (f"--only {', '.join(only)} matched 0 doctest cases in {exe.name}"
                           + (f"; declared in {', '.join(owners)} (is that file in the mc2_tests target, and is the binary rebuilt?)"
                              if owners else "; no tests/unit/test_*.cpp declares it"))
    if asan:
        # The allocation probe owns leak checks; ASan supplies bounds and lifetime evidence.
        env.setdefault("ASAN_OPTIONS", "detect_leaks=0:halt_on_error=0:print_stacktrace=1")
    if not (only or asan or os.environ.get("MC2_GATE_NIGHTLY") == "1"):
        names = unit_cases(command, env)
        if names:
            return _unit_verdict(run_unit_parts(command, env, names), "", started)
        print("[contracts] mc2_tests: the list of cases cannot be read: one process, judged by its exit code")
    unit_log = Path(tempfile.gettempdir()) / f"mc2_tests_{os.getpid()}.log"
    run_started = time.monotonic()
    rc = run_with_tree_timeout(command, REPO_ROOT, env, UNIT_RUN_TIMEOUT_S, log_path=unit_log)
    if only:
        print(f"[contracts] run seconds={time.monotonic() - run_started:.3f}")
    if rc:
        print_failed_cases(unit_log)
    try:
        unit_log.unlink()
    except OSError:
        pass
    return _unit_verdict(rc, "asan " if asan else "", started)


def _unit_verdict(rc, tag, started):
    if rc is None:
        return False, f"{tag}doctest TIMED OUT after {UNIT_RUN_TIMEOUT_S}s (process tree killed)"
    verdict = "passed" if rc == 0 else f"failed (rc={rc})"
    return rc == 0, f"{tag}doctest {verdict} in {time.monotonic() - started:.0f}s"


def run_python_harnesses():
    passed = True
    for path in PY_HARNESSES:
        result = subprocess.run([sys.executable, str(REPO_ROOT / path)], cwd=REPO_ROOT,
                                **console_child.child_kwargs())
        ok = result.returncode == 0
        print(f"  [{'PASS' if ok else 'FAIL'}] {path} (rc={result.returncode})")
        passed = ok and passed
    return passed


def build_and_run_order_seam(run, cache=False, jobs=None, seam_tree=None, seam_prebuilt=False):
    """Separate linkage avoids the standalone TacticalOrder stubs."""
    from bootstrap_worktree_build import cache_args
    bdir = REPO_ROOT / (seam_tree or ("build-cc-order-seam" if cache else "build64-order-seam"))
    cache_env = None
    if cache:
        deps_guard.drop_dead_drive_state(bdir)
        object_sources.guard_before(bdir, REPO_ROOT)
        cfg, cache_env = cached_configure(REPO_ROOT, bdir, cache_args(str(REPO_ROOT)))
        build = [cmake_exe(), "--build", str(bdir), "--target", "mc2_authored_order_seam",
                 "--parallel", str(jobs or "2").lstrip("j")]
        # --seam-tree: an already configured Ninja tree of the root project (tools/build_all_targets.py passes its own). The seam
        # links that tree's mc2 objects, so building it there costs the test TUs and a link instead of a second mc2 compile.
        # --seam-prebuilt: that tree's own build already produced the seam (build_all_targets builds it with stage 1); only the
        # exe is looked up, and a missing one fails here.
        commands = [] if seam_prebuilt else [build] if seam_tree else [cfg, build]
    else:
        commands = [
            [cmake_exe(), "-S", str(REPO_ROOT), "-B", str(bdir), "-A", "x64", *cache_args(str(REPO_ROOT))],
            [cmake_exe(), "--build", str(bdir), "--config", "RelWithDebInfo", "--target", "mc2_authored_order_seam",
             "--parallel", str(jobs or "2").lstrip("j")],
        ]
    for command in commands:
        if cache:
            with (build_tokens.pooled_command(command, label="order seam") if "--build" in command
                  else contextlib.nullcontext(command)) as command:
                rc, output = bd.run(command, REPO_ROOT, "order_seam", "cached", None, vcvars=True, capture=True, env=cache_env)
            if rc:
                print(output)
                return False
            continue
        result = subprocess.run(command, cwd=REPO_ROOT, timeout=900, capture_output=True,
                                text=True, **console_child.child_kwargs(redirected=True))
        if result.returncode:
            print(result.stdout + result.stderr)
            return False
    exe = bdir / ("mc2_authored_order_seam.exe" if cache else "RelWithDebInfo/mc2_authored_order_seam.exe")
    if cache and not exe.is_file():
        print(f"  missing {exe}")
        return False
    if not run:
        return True
    # Engine-linked fixtures use relative paths; keep them away from worktree scratch.
    with tempfile.TemporaryDirectory(prefix="mc2-order-seam-") as fixture_dir:
        shutil.copytree(REPO_ROOT / "tests/fixtures/brain_runtime",
                        Path(fixture_dir) / "tests/fixtures/brain_runtime")
        shutil.copytree(REPO_ROOT / "tests/fixtures/saves",
                        Path(fixture_dir) / "tests/fixtures/saves")
        command = [str(exe), "--no-breaks"]
        census = "AuthoredOrderProduction/read-only stock and mod mission Part census"
        env = dict(os.environ)
        env.pop("MC2_SEAM_DISCONNECT_ADAPTER", None)
        env.pop("MC2_SEAM_DISCONNECT_EXECUTION", None)
        env.pop("AUTHORED_SEAM_DISCONNECT_EXECUTION", None)
        positive = subprocess.run(command + ["--test-case-exclude=" + census], cwd=fixture_dir, env=env, timeout=60,
                                  **console_child.child_kwargs())
        if positive.returncode:
            return False
        if Path("A:/Games/mc2-opengl").is_dir():
            census_result = subprocess.run(command + ["--test-case=" + census], cwd=fixture_dir,
                                           env=env, timeout=60, **console_child.child_kwargs())
            print(f"  [{'PASS' if census_result.returncode == 0 else 'FAIL'}] installed-content census")
            if census_result.returncode:
                return False
        else:
            print("  [SKIP] installed-content census (A:/Games/mc2-opengl absent)")
        env["MC2_SEAM_DISCONNECT_ADAPTER"] = "1"
        negative = subprocess.run(command + ["--test-case=AuthoredOrderProduction/parsed patrol and traverse reach real general setter"],
                                  cwd=fixture_dir, env=env, capture_output=True,
                                  text=True, timeout=60,
                                  **console_child.child_kwargs(redirected=True))
        # Only an installation assertion failure proves adapter dependence; a crash cannot.
        controlled = negative.returncode == 1 and "CHECK( installed )" in negative.stdout
        print(f"  [{'PASS' if controlled else 'FAIL'}] adapter-disconnected negative control "
              f"(rc={negative.returncode}, positive installation assertion failed={controlled})")
        if not controlled:
            print(negative.stdout + negative.stderr)
            return False
        env.pop("MC2_SEAM_DISCONNECT_ADAPTER", None)
        env["AUTHORED_SEAM_DISCONNECT_EXECUTION"] = "1"
        negative = subprocess.run(command + ["--test-case=AuthoredOrderProduction/standing route moves and survives general writes"],
                                  cwd=fixture_dir, env=env, capture_output=True,
                                  text=True, timeout=60,
                                  **console_child.child_kwargs(redirected=True))
        controlled = (negative.returncode == 1 and
                      "CHECK( cursor_sequence )" in negative.stdout and
                      "CHECK( general_slot_authored )" in negative.stdout and
                      "REQUIRE" not in negative.stdout)
        print(f"  [{'PASS' if controlled else 'FAIL'}] execution-disconnected negative control "
              f"(rc={negative.returncode}, movement and persistence assertions failed={controlled})")
        if not controlled:
            print(negative.stdout + negative.stderr)
        return controlled


def main(argv=None):
    ap = argparse.ArgumentParser(description="Build and optionally run doctest and Python contracts.")
    ap.add_argument("--run", action="store_true")
    ap.add_argument("--only", action="append",
                    help="a migrated contract name (runs name/*) or a doctest case name/wildcard (repeatable)")
    ap.add_argument("--full-program", action="store_true",
                    help="with --only: run the selected cases in mc2_tests, brought up to date first, instead of building a program for them")
    ap.add_argument("--seam", action="store_true",
                    help="also build and run the engine-linked authored-order seam (a second engine build; off by default)")
    ap.add_argument("--config", default="RelWithDebInfo", choices=("RelWithDebInfo",))
    ap.add_argument("--unit", action="store_true", help="compatibility flag; native contracts now use doctest")
    ap.add_argument("--unit-only", action="store_true", help="omit Python contract suites")
    ap.add_argument("--python-only", action="store_true", help="run only Python contracts; merge gate reuses its verified native unit receipt")
    ap.add_argument("--asan", action="store_true", help="MSVC AddressSanitizer; implies --unit-only")
    ap.add_argument("--preset", choices=bd.PRESETS, help="compiler preset; omitted preserves the MSVC trees")
    ap.add_argument("--keep-going", action="store_true", help="Ninja -k 0 / NMake /K in the selected preset tree")
    ap.add_argument("--compile-cache", action="store_true",
                    help="Ninja trees (build-cc-*) through the shared sccache, PCH off; not with --preset")
    ap.add_argument("--seam-tree", help="with --compile-cache: build the order seam in this configured root-project Ninja tree "
                                        "(relative to the repo) instead of its own build-cc-order-seam")
    ap.add_argument("--seam-prebuilt", action="store_true",
                    help="with --seam-tree: do not build the seam, require its exe there (built by the caller's own build)")
    ap.add_argument("--build-root", help="parent directory for the doctest build tree")
    ap.add_argument("--log-dir", help="complete mc2_tests configure/build logs")
    ap.add_argument("-j", dest="jobs", help="parallel jobs")
    args = ap.parse_args(argv)
    if args.python_only and (not args.run or args.only or args.unit_only or args.unit or args.asan or args.seam):
        ap.error("--python-only needs --run and cannot select native unit/seam checks")
    if args.full_program and not args.only:
        ap.error("--full-program needs --only")
    if args.seam_prebuilt and not args.seam_tree:
        ap.error("--seam-prebuilt needs --seam-tree")
    if args.seam_tree and not args.compile_cache:
        ap.error("--seam-tree needs --compile-cache (the Ninja single-config layout)")
    if args.compile_cache and args.preset:
        ap.error("--compile-cache is the MSVC cl.exe path; do not combine it with --preset")
    if args.asan and bd.is_clang(args.preset):
        ap.error("--asan runtime deployment is currently MSVC-only")
    os.environ.setdefault("_MSPDBSRV_ENDPOINT_", f"sol-s4b2-contracts-{os.getpid()}")
    if args.only:
        args.only = expand_file_selection(args.only)
        # The production seam's sources are not part of the standalone unit tier.
        seam = re.search(r'add_executable\(mc2_authored_order_seam\b(.*?)\)',
                         (REPO_ROOT / "CMakeLists.txt").read_text(encoding="utf-8"), re.S)
        seam_sources = set(re.findall(r'tests/unit/\w+\.cpp', seam.group(1))) if seam else set()
        if seam_sources.intersection(case_owner(args.only)):
            ap.error("selection belongs to mc2_authored_order_seam, not the standalone unit tier; "
                     "build with: ninja -C build64-ninja mc2_authored_order_seam "
                     "(or py -3 scripts/ninja_build.py mc2_authored_order_seam)")
        unknown = unknown_selection(args.only)
        if unknown:
            ap.error("no registered contract or doctest case matches: " + ", ".join(sorted(unknown))
                     + " (--only takes a contract name, a TEST_CASE name/wildcard, or a tests/unit file such as test_vk_rt_scene)")
    if args.python_only:
        ok = True
        print("[contracts] Python-only selection; native units are not rerun")
    else:
        import contracts_cache as cc
        receipt_tip = cc.clean_tip(str(REPO_ROOT))
        full_unit = args.run and not (args.only or args.asan)
        if args.run:
            # A selective failure contradicts any earlier full-unit PASS too.
            cc.record_tip_pass(str(REPO_ROOT), "native_unit", receipt_tip, False)
        ok, info = build_and_run_unit_tests(args.config, args.run, args.asan, args.only,
                                           preset=args.preset, keep_going=args.keep_going,
                                           log_dir=args.log_dir, jobs=args.jobs, cache=args.compile_cache, build_root=args.build_root,
                                           full_program=args.full_program)
        if full_unit:
            cc.record_tip_pass(str(REPO_ROOT), "native_unit", receipt_tip, ok)
        print(f"  [{'PASS' if ok else 'FAIL'}] mc2_tests: {info}")
        if not ok:
            return 1
    if args.seam and not (args.asan or args.only):
        if args.build_root and not args.seam_tree:
            args.seam_tree = str(Path(args.build_root) / ("build-cc-order-seam" if args.compile_cache else "build64-order-seam"))
        try:
            ok = build_and_run_order_seam(args.run, args.compile_cache, args.jobs, args.seam_tree, args.seam_prebuilt)
        except subprocess.TimeoutExpired as error:
            print(f"  [TIMEOUT] production seam ({error.timeout}s), not a compiler failure")
            return 124
        print(f"  [{'PASS' if ok else 'FAIL'}] mc2_authored_order_seam")
        if not ok:
            return 1
    if args.run and not (args.unit_only or args.asan or args.only):
        ok = run_python_harnesses()
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
