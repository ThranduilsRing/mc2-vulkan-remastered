"""Keep the harness cursor guard off the real desktop for every test in this directory.

WHY: tests that run the smoke runner against a fake child construct a real CursorGuard, whose
watchdog calls ClipCursor(NULL) every 20 ms and restores the pointer on exit. On a machine a person
is using that takes the mouse from them (owner incident 2026-10-10). MC2_CURSOR_GUARD_OFF=1 makes
smoke_lib.win_input issue no win32 call of any kind.
"""
import importlib
import os
import re
import sys
import tempfile

# deploy_payload imports as a top-level module from scripts/ (as every deploy test does it); resolved here, not by import order.
_SCRIPTS = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
for _p in (os.path.dirname(_SCRIPTS), _SCRIPTS):   # repo root (scripts.deploy_payload), scripts/ (deploy_payload)
    if _p not in sys.path:
        sys.path.insert(0, _p)
os.environ["MC2_CURSOR_GUARD_OFF"] = "1"
os.environ["MC2_BUILD_LEDGER"] = "0"   # tests never append to the real state/build-ledger.csv (scripts/build_ledger.py)
os.environ["MC2_NIGHTLY_GUARD_OPS"] = os.path.join(tempfile.gettempdir(), f"mc2-nightly-guard-test-{os.getpid()}")   # nightly_guard refusals in tests never write the live W135/guard-alarms


def _git_bash_first():
    """A PATH with System32/WindowsApps ahead of Git (the dispatcher-launched gate's) makes shutil.which("bash") the WSL launcher,
    which prints UTF-16 NULs instead of running the script (merge-1217-025038). Put Git's usr/bin first for every test here."""
    import shutil
    found = (shutil.which("bash") or "").lower()
    if sys.platform != "win32" or (found and "system32" not in found and "windowsapps" not in found):
        return
    git = shutil.which("git")
    if not git:
        return
    root = os.path.dirname(os.path.normpath(git))   # <Git>/cmd, <Git>/bin or <Git>/mingw64/bin
    for _ in range(3):
        root = os.path.dirname(root)
        d = os.path.join(root, "usr", "bin")
        if os.path.isfile(os.path.join(d, "bash.exe")):
            os.environ["PATH"] = d + os.pathsep + os.environ.get("PATH", "")
            return


_git_bash_first()
import console_child  # noqa: E402

os.environ.update(console_child.scratch_env())   # pytest folders never on C:, also when a check starts pytest without pc_run (12-23: 1.4 GB there)
tempfile.tempdir = None
console_child.quiet_test_git()   # one process per git call in test repos
os.environ.setdefault("MC2_LINT_SLOTS_DIR", os.path.join(tempfile.gettempdir(), f"mc2-lint-slots-test-{os.getpid()}"))   # lint tests never share the real host slots
os.environ["MC2_NO_CPU_PIN"] = "1"
# A private build-token pool per test process: a test that reaches ninja_build or a harness build queues in a fake pool, never in the lanes' live one.
os.environ["MC2_BUILD_TOKEN_DIR"] = os.path.join(tempfile.gettempdir(), f"mc2-build-tokens-test-{os.getpid()}")
os.environ["MC2_BUILD_POOL_FILE"] = os.path.join(tempfile.gettempdir(), f"mc2-build-pool-test-{os.getpid()}")   # absent file: cpu_count - 4
os.environ["MC2_BUILD_EDGES"] = "0"   # no `ninja -n` probes from tests
os.environ["MC2_BOX_INFRA_STATE"] = os.path.join(tempfile.gettempdir(), f"mc2-box-infra-test-{os.getpid()}.json")   # gate tests never touch the real BOX_INFRA memory
os.environ["MC2_BOX_PROOFS"] = os.path.join(tempfile.gettempdir(), f"mc2-box-proofs-test-{os.getpid()}")   # box_run tests never write the real proofs archive

# Precheck receipts go to a private dir in tests, never to the real A:/Games/mc2-ops/precheck (a mocked git_out once left a forged abc.json there).
# 12-17: lane installs root (smoke_lib.paths LANE_INSTALL_ROOT, A:) -> a private temp dir: gc/ownership tests never see real installs.
os.environ["MC2_LANE_INSTALL_ROOT"] = os.path.join(tempfile.gettempdir(), f"mc2-lane-installs-test-{os.getpid()}")
os.environ["MC2_LANE_SEED"] = os.path.join(tempfile.gettempdir(), f"mc2-lane-seed-test-{os.getpid()}", "_lean-seed")   # absent: the lanes' real seed is never seen
os.environ["MC2_LANE_END_REAP"] = "0"  # lane_slot/make_wt release never reap real lane installs from a test
os.environ["MC2_PRECHECK_RECEIPTS"] = os.path.join(tempfile.gettempdir(), f"mc2-precheck-receipts-test-{os.getpid()}")
# A private host lease file per test process: tests that spawn a fake engine contend with each other, never with the lanes
# (scripts/smoke_lib/host_lease.py raises when a test reaches the real lease without this).
# xdist workers inherit the controller's path, so each worker gets its own file (a shared one made parallel lease tests race).
if os.environ.get("PYTEST_XDIST_WORKER") or not os.environ.get("MC2_HOST_LEASE_PATH"):
    os.environ["MC2_HOST_LEASE_PATH"] = os.path.join(tempfile.gettempdir(), f"mc2-host-lease-test-{os.getpid()}.json")


# The gate sets MC2_IN_GATE only on game-launching stages (merge_gate.gate_env); a test run that inherits it from an
# outer shell would change lease priority and trip the nested-gate refusal, so every test starts without it.
import pytest  # noqa: E402


@pytest.fixture(autouse=True)
def _no_save_dir_leak():
    """nofocus.ensure_save_dir makes a mc2-save-* dir per engine spawn; remove the empty ones so the suite leaves nothing in %TEMP%."""
    yield
    for name in ("smoke_lib.nofocus", "scripts.smoke_lib.nofocus"):
        if name in sys.modules:
            sys.modules[name].cleanup_auto_save_dirs()


@pytest.fixture
def deploy_tmp_path(tmp_path):
    """Deploy fixtures must exercise permitted installs, never the system-drive refusal."""
    if os.name == "nt" and tmp_path.drive.casefold() == os.environ.get("SystemDrive", "C:").casefold():
        from pathlib import Path
        from smoke_lib.paths import SCRATCH_ROOT
        scratch = Path(SCRATCH_ROOT)
        scratch.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="deploy-test-", dir=scratch) as work:
            yield Path(work)
    else:
        yield tmp_path


@pytest.fixture(autouse=True)
def _fixture_deploys_tolerate_failed_cooks(monkeypatch, request):
    """box-data-overlay (W147) made a failed deploy cook exit non-zero unless --allow-stock-trees; the fixture installs hold fake
    textures the real cooks reject, so fixture deploys run as --allow-stock-trees (test_deploy_bootstrap tests the flag itself)."""
    if request.module.__name__.rsplit(".", 1)[-1] == "test_deploy_bootstrap":
        return
    for name in deploy_modules_named_by(request.module):
        monkeypatch.setattr(importlib.import_module(name), "ALLOW_STOCK_TREES", True)   # imports it: never depends on what ran before


def deploy_modules_named_by(module):
    """The deploy_payload module names a test module deploys through (`deploy_payload` and/or `scripts.deploy_payload`), read from its
    source: only test modules that name deploy_payload get the --allow-stock-trees default, whatever was imported before them."""
    try:
        with open(module.__file__, encoding="utf-8") as fh:
            text = fh.read()
    except (OSError, AttributeError, UnicodeDecodeError):
        return []
    names = []
    if "scripts.deploy_payload" in text or re.search(r"from scripts import [^\n]*\bdeploy_payload\b", text):
        names.append("scripts.deploy_payload")
    if re.search(r"(?<![.\w])deploy_payload\b", text):
        names.append("deploy_payload")
    return names


@pytest.fixture(autouse=True)
def _private_slot_locks(monkeypatch, tmp_path):
    """scripts/slot_lock.py reads/writes slot lock records, queue/running and guard alarms under a private ops dir: a test never sees the live
    lanes' locks (a fixture slot named mc2-slot03 would read lane 150's live lock) and never writes the live state."""
    monkeypatch.setenv("MC2_SLOT_LOCK_OPS", str(tmp_path / "slot-lock-ops"))


@pytest.fixture(autouse=True)
def _no_live_one_card_switch(monkeypatch):
    """The owner's live A:/Games/mc2-ops/GPU_ONE_CARD must not change slot counts in tests (it reddened merge-1121n attempt 1)."""
    monkeypatch.setenv("MC2_TEST_NO_ONE_CARD", "1")


@pytest.fixture(autouse=True)
def _tests_build_in_temp_roots(monkeypatch):
    """Tests configure trees under tmp_path, outside the cache-covered roots; configure_ninja refuses that unless MC2_ALLOW_COLD=1
    (the refusal itself is tested with the variable removed)."""
    monkeypatch.setenv("MC2_ALLOW_COLD", "1")


@pytest.fixture(autouse=True)
def _same_child_priority_in_every_board(monkeypatch):
    """A lane board runs at idle priority and a merge board below normal; children take their parent's class (console_child.child_class). A test
    that checks spawn flags must see the same class in both. test_console_child.py has the real own_class()."""
    for name in ("console_child", "scripts.console_child"):
        module = sys.modules.get(name)
        if module is not None and hasattr(module, "own_class"):
            monkeypatch.setattr(module, "real_own_class", module.own_class, raising=False)
            monkeypatch.setattr(module, "own_class", lambda: 0x4000)


@pytest.fixture(autouse=True)
def _box_not_retired_in_tests(monkeypatch):
    """The live A:/Games/mc2-ops/BOX says retired=1 (12-08); the box_run/merge_gate row tests drive a fake box, so they never read it
    (test_box_retired.py reads its own BOX file with the variable removed)."""
    monkeypatch.setenv("MC2_BOX_RETIRED", "0")


@pytest.fixture(autouse=True)
def _no_live_pak_pin_or_hang_log(monkeypatch, tmp_path):
    """The repo's scripts/pak-pin.json would refuse the repack paths their own tests drive (test_pak_pin.py re-enables it), and a test
    must never write the live state/gate-hang.jsonl or pak-rewrite.jsonl (their NOW alarms)."""
    monkeypatch.setenv("MC2_PAK_PIN_FILE", "none")
    monkeypatch.setenv("MC2_GATE_HANG_LOG", str(tmp_path / "gate-hang.jsonl"))
    monkeypatch.setenv("MC2_PAK_REWRITE_LOG", str(tmp_path / "pak-rewrite.jsonl"))


@pytest.fixture(autouse=True)
def _no_inherited_gate_flag(monkeypatch):
    monkeypatch.delenv("MC2_IN_GATE", raising=False)
    # 12-17 merge-1217-130726/135328: merge_run runs the contracts board with MC2_BOX_MERGE=1, which put test_box_enforce /
    # test_build_tokens in merge mode (-j16, a merge ticket, a smaller elastic burst): 4 "flakes" on every merge board, green alone.
    # A test that wants a merge/grant/warm role sets it itself.
    for name in ("MC2_BOX_MERGE", "MC2_MERGE_PRIORITY", "MC2_POOL_GRANT", "_MC2_WARM_BUILD", "MC2_ELASTIC_JOBS"):
        monkeypatch.delenv(name, raising=False)
    monkeypatch.setenv("MC2_NO_RECEIPT_CHECK", "1")   # batch tests drive lane_merge without a precheck receipt (R2)


@pytest.fixture
def local_gate_host(monkeypatch):
    """Exercise local gate stages with synthetic children and an available gate GPU."""
    import merge_gate
    from smoke_lib import host_lease

    monkeypatch.setattr(host_lease, "gate_device", lambda *a, **k: ("2070", "nvidia geforce rtx 2070"))
    monkeypatch.setattr(merge_gate, "box_available", lambda *args: False)


class NoLock:
    """Stand-in for ninja_build.TreeLock: never touches <repo>/build64-tests (merge_gate's harnesses row holds it ~17 min)."""
    def __init__(self, *a, **k):
        pass

    def acquire(self, *_):
        return True

    def close(self):
        pass

    def holder(self):
        return "test"

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        return None


@pytest.fixture(autouse=True)
def stub_harness_tree_lock(request, monkeypatch):
    """Tests never wait on the real build/precheck tree locks (stalled ~805 s twice in the gate): every TreeLock in an
    already-imported module is stubbed in-process, and MC2_TEST_NO_TREELOCK=1 makes the real classes no-ops in subprocess
    children (honoured only when PYTEST_CURRENT_TEST is set, so the gate itself always locks).
    Opt out with @pytest.mark.real_treelock (tests of the lock itself; they must use temp-dir locks)."""
    if request.node.get_closest_marker("real_treelock"):
        monkeypatch.delenv("MC2_TEST_NO_TREELOCK", raising=False)
        return
    monkeypatch.setenv("MC2_TEST_NO_TREELOCK", "1")
    for name in ("tools.build_contract_harnesses", "build_contract_harnesses"):
        mod = sys.modules.get(name)
        if mod is None and name.startswith("tools."):
            try:
                mod = importlib.import_module(name)
            except ImportError:
                continue
        if mod is not None and hasattr(mod, "TreeLock"):
            monkeypatch.setattr(mod, "TreeLock", NoLock)
    for name in ("ninja_build", "scripts.ninja_build", "lane_merge", "tools.lane_merge", "lane_precheck", "tools.lane_precheck"):
        mod = sys.modules.get(name)
        if mod is not None and hasattr(mod, "TreeLock"):
            monkeypatch.setattr(mod, "TreeLock", NoLock)
