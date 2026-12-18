"""Shared content-addressed cook cache: hit, miss, concurrent miss, corrupt entry (fake cooker)."""
import hashlib
import os
import shutil
import sys
import threading
import time
from pathlib import Path
from types import SimpleNamespace

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import kit_payload as kit


@pytest.fixture
def world(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_COOK_CACHE", str(tmp_path / "cook-cache"))
    monkeypatch.delenv("MC2_KIT_STORE", raising=False)
    store = tmp_path / "store"
    rows = []
    for i in range(3):
        rel = f"data/model_overrides/t/pristine_intact_lod{i}.glb"
        p = store / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(rel.encode())
        rows.append(dict(path=rel, bytes=p.stat().st_size, sha256=kit.sha(p)))
    manifest = dict(schema=1, store=str(store), assets=[dict(id="t", source_bake_tag="r2")], files=rows)
    return tmp_path, store, manifest


def install(world, name):
    tmp, store, _ = world
    target = tmp / name
    shutil.copytree(store, target / kit.KIT_REL)
    return target


def cooker_for(target, calls, delay=0):
    def cook(command, **kwargs):
        if delay:
            threading.Event().wait(delay)
        calls.append(command)
        key = hashlib.sha256(command[1].encode()).hexdigest()[:16]
        cache = target / "cache/content-model"
        cache.mkdir(parents=True, exist_ok=True)
        (cache / f"model-{key}.mci").write_bytes(b"recipe " + key.encode())
        return SimpleNamespace(returncode=0, stdout="", stderr=f"[CONTENT_COOK] key={key} cache=miss")
    return cook


def exe(world, name, content):
    p = world[0] / name
    p.write_bytes(content)
    return p


def test_second_fresh_install_hits_with_a_different_importer_exe(world):
    manifest = world[2]
    calls = []
    a, b = install(world, "a"), install(world, "b")
    kit.finish(a, manifest, exe(world, "a.exe", b"worktree 1"), cooker_for(a, calls), importer_key="src")
    assert len(calls) == 3
    kit.finish(b, manifest, exe(world, "b.exe", b"worktree 2"), cooker_for(b, calls), importer_key="src")
    assert len(calls) == 3  # hit: same sources, different exe bytes, no cook
    names = lambda t: sorted(p.name for p in (t / "cache/content-model").glob("*.mci"))
    assert names(a) == names(b)


def test_source_key_change_misses(world):
    manifest = world[2]
    calls = []
    a, b = install(world, "a"), install(world, "b")
    tool = exe(world, "t.exe", b"x")
    kit.finish(a, manifest, tool, cooker_for(a, calls), importer_key="k1")
    kit.finish(b, manifest, tool, cooker_for(b, calls), importer_key="k2")
    assert len(calls) == 6


def test_corrupt_cache_entry_is_recooked_and_healed(world):
    manifest = world[2]
    calls = []
    a, b, c = (install(world, n) for n in "abc")
    tool = exe(world, "t.exe", b"x")
    kit.finish(a, manifest, tool, cooker_for(a, calls), importer_key="k")
    entry = next(kit.cook_cache_root().glob("models/*/*/model-*.mci"))
    entry.write_bytes(b"corrupted!")  # sha mismatch
    kit.finish(b, manifest, tool, cooker_for(b, calls), importer_key="k")
    assert len(calls) == 4  # only the corrupted model recooked
    kit.finish(c, manifest, tool, cooker_for(c, calls), importer_key="k")
    assert len(calls) == 4  # healed entry hits again


def test_cooking_in_an_install_does_not_mutate_the_cache(world):
    manifest = world[2]
    calls = []
    a, b = install(world, "a"), install(world, "b")
    tool = exe(world, "t.exe", b"x")
    kit.finish(a, manifest, tool, cooker_for(a, calls), importer_key="k")
    kit.finish(b, manifest, tool, cooker_for(b, calls), importer_key="k")
    cached = {p.name: p.read_bytes() for p in kit.cook_cache_root().glob("models/*/*/model-*.mci")}
    # a later cook in b (new key) must detach linked recipes before writing in place
    for p in (b / "cache/content-model").glob("model-*.mci"):
        p.write_bytes(b"installed copy mutated")
    kit.finish(b, manifest, tool, cooker_for(b, calls), importer_key="k2")
    after = {p.name: p.read_bytes() for p in kit.cook_cache_root().glob("models/*/*/model-*.mci")}
    assert cached == after


def test_concurrent_miss_cooks_once(world):
    manifest = world[2]
    calls, errors = [], []
    targets = [install(world, n) for n in "ab"]
    tool = exe(world, "t.exe", b"x")
    gate = threading.Barrier(2)

    def run(t):
        try:
            gate.wait()
            kit.finish(t, manifest, tool, cooker_for(t, calls, delay=0.3), importer_key="k")
        except Exception as exc:  # noqa: BLE001
            errors.append(exc)

    threads = [threading.Thread(target=run, args=(t,)) for t in targets]
    [t.start() for t in threads]
    [t.join() for t in threads]
    assert not errors
    assert len(calls) == 3  # the second deploy waited for the first cook and hit


def test_prune_keeps_recent_and_protected(tmp_path):
    root = tmp_path / "c"
    now = time.time()
    for i in range(12):
        d = root / f"k{i}"
        d.mkdir(parents=True)
        age = 0 if i == 11 else 30 * 86400 + i
        os.utime(d, (now - age, now - age))
    kit.prune_cook_cache(root, "k0")
    left = {d.name for d in root.iterdir()}
    assert "k11" in left and "k0" in left  # protected: fresh / current key
    assert len(left) < 12  # stale keys beyond the retention window are gone


def test_finish_keeps_recipes_it_does_not_own(world):
    # The vehicle kit's finish shares cache/content-model with the industrial kit's: it must not retire their recipes.
    manifest = world[2]
    calls = []
    a = install(world, "a")
    other = a / "cache/content-model/model-ffffffffffffffff.mci"
    other.parent.mkdir(parents=True, exist_ok=True)
    other.write_bytes(b"another kit's recipe")
    kit.finish(a, manifest, exe(world, "a.exe", b"x"), cooker_for(a, calls), importer_key="src")
    assert other.is_file()


def test_cache_hit_on_linked_recipes_does_not_rehash_them(world, monkeypatch):
    manifest = world[2]
    calls = []
    tool = exe(world, "t.exe", b"x")
    a, b, c = (install(world, n) for n in "abc")
    kit.finish(a, manifest, tool, cooker_for(a, calls), importer_key="k")
    kit.finish(b, manifest, tool, cooker_for(b, calls), importer_key="k")  # links the entries (verified, recorded)
    hashed = []
    real = kit.sha
    monkeypatch.setattr(kit, "sha", lambda p: hashed.append(Path(p).name) or real(p))
    kit.finish(c, manifest, tool, cooker_for(c, calls), importer_key="k")
    assert len(calls) == 3
    assert not [n for n in hashed if n.endswith(".mci")], hashed  # recipes trusted by inode+size+mtime
    # a size change on the shared inode is never trusted
    entry = next(kit.cook_cache_root().glob("models/*/*/model-*.mci"))
    entry.write_bytes(b"corrupted!")
    d = install(world, "d")
    kit.finish(d, manifest, tool, cooker_for(d, calls), importer_key="k")
    assert len(calls) == 4


def test_shared_store_receipts_skip_rehash_across_installs(tmp_path, monkeypatch):
    f = tmp_path / "ref.glb"
    f.write_bytes(b"glb bytes")
    shared = kit.HashReceipts(tmp_path / "shared.json")
    first = kit.HashReceipts(tmp_path / "a.json", shared=shared)
    want = first.digest(f)
    first.save()
    monkeypatch.setattr(kit, "sha", lambda p: pytest.fail("rehashed"))
    second = kit.HashReceipts(tmp_path / "b.json", shared=kit.HashReceipts(tmp_path / "shared.json"))
    assert second.digest(f) == want


def test_concurrent_table_writes_from_threads_do_not_collide(tmp_path):
    """Two deploys finishing together in one process share a pid; each must write its own temp file."""
    table, errors = tmp_path / "inode-sums.json", []
    gate = threading.Barrier(2)

    def run():
        try:
            gate.wait()
            for i in range(300):
                kit.write_table(table, {"row": i})
        except Exception as exc:  # noqa: BLE001
            errors.append(exc)

    threads = [threading.Thread(target=run) for _ in range(2)]
    [t.start() for t in threads]
    [t.join() for t in threads]
    assert not errors
    assert not list(tmp_path.glob("*.tmp"))


# ---- GUARD cook-cache 12-18: A:/mc2-cook-cache/models reached 182 GB (one 1.8 GB key per importer-source change, ~8/h, a 24 h protect
# window that evicted nothing). Recipes are byte-identical across keys, so the store dedups them; keys are LRU-capped.
def _key(root, name, age, size=0, now=None):
    d = root / "models" / name / "g"
    d.mkdir(parents=True)
    if size:
        (d / f"model-{name}.mci").write_bytes(os.urandom(size))
    t = (now or time.time()) - age
    os.utime(d.parent, (t, t))
    return d.parent


def test_new_importer_key_with_identical_output_writes_no_new_cache_bytes(world):
    manifest = world[2]
    calls = []
    a, b = install(world, "a"), install(world, "b")
    tool = exe(world, "t.exe", b"x")
    kit.finish(a, manifest, tool, cooker_for(a, calls), importer_key="k1")
    one = kit.cook_cache_bytes(kit.cook_cache_root())
    kit.finish(b, manifest, tool, cooker_for(b, calls), importer_key="k2")
    assert len(calls) == 6                                   # a new key still cooks (correctness unchanged)
    assert kit.cook_cache_bytes(kit.cook_cache_root()) - one < 1024  # ...but identical recipes share one blob each (only row.json grows)
    assert len(list((kit.cook_cache_root() / "blobs").glob("*.mci"))) == 3


def test_prune_no_longer_keeps_every_key_from_the_last_day(tmp_path):
    for i in range(12):
        _key(tmp_path, f"k{i:02d}", 3600 + i * 60)          # all an hour old: the old 24 h window kept all 12
    kit.prune_cook_cache(tmp_path / "models", "k11", alive=lambda pid: False)
    left = {d.name for d in (tmp_path / "models").iterdir()}
    assert len(left) <= kit.COOK_KEEP_KEYS + 1 and "k11" in left


def test_prune_lru_cap_evicts_oldest_but_never_current_or_in_use(tmp_path, capsys):
    now = time.time()
    for i in range(5):
        _key(tmp_path, f"k{i}", 7200 + (5 - i) * 600, size=1000, now=now)   # k0 oldest
    (tmp_path / "models" / "k0" / ".inuse-4242").touch()                     # a live deploy holds the oldest key
    os.utime(tmp_path / "models" / "k0", (now - 99999, now - 99999))
    total = kit.prune_cook_cache(tmp_path / "models", "k1", cap=2500, alive=lambda pid: pid == 4242)
    left = {d.name for d in (tmp_path / "models").iterdir()}
    assert {"k0", "k1"} <= left and total <= 2500
    assert "k2" not in left                                  # oldest evictable went first
    assert "ALARM" not in capsys.readouterr().err


def test_prune_dead_marker_does_not_protect(tmp_path):
    k = _key(tmp_path, "k0", 7200, size=5000)
    (k / ".inuse-999").touch()
    os.utime(k, (time.time() - 7200,) * 2)
    kit.prune_cook_cache(tmp_path / "models", "other", cap=100, alive=lambda pid: False)
    assert not k.exists()                                    # a dead deploy's marker never pins a key


def test_prune_over_cap_with_only_live_keys_alarms(tmp_path, capsys):
    _key(tmp_path, "k0", 7200, size=5000)
    kit.prune_cook_cache(tmp_path / "models", "k0", cap=100, alive=lambda pid: False)
    assert "ALARM GUARD cook-cache" in capsys.readouterr().err


def test_unreferenced_blobs_are_collected(tmp_path):
    blobs = tmp_path / "blobs"
    blobs.mkdir()
    (blobs / "dead.mci").write_bytes(b"x" * 10)
    (tmp_path / "models").mkdir()
    kit.prune_cook_cache(tmp_path / "models", "none", cap=10**9)
    assert not (blobs / "dead.mci").exists()
