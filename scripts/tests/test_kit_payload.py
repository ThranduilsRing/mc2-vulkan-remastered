"""Pinned kit deploy regression cases (no engine process needed)."""
import hashlib
import json
from pathlib import Path
import sys
from types import SimpleNamespace

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import kit_payload as kit


@pytest.fixture(autouse=True)
def _private_cook_cache(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_COOK_CACHE", str(tmp_path / "cook-cache"))


def package(tmp_path, monkeypatch):
    store = tmp_path / "store"
    store.mkdir()
    paths = [f"data/model_overrides/test/pristine_intact_lod{i}.glb" for i in range(3)]
    rows = []
    for rel in paths:
        p = store / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(rel.encode())
        rows.append(dict(path=rel, bytes=p.stat().st_size, sha256=kit.sha(p)))
    manifest = dict(schema=1, store=str(store), assets=[dict(id="test", source_bake_tag="r2")], files=rows)
    monkeypatch.delenv("MC2_KIT_STORE", raising=False)
    return manifest, store


@pytest.mark.parametrize("shared_lods", [False, True])
def test_cooks_then_validates_receipt_and_repairs_corrupt_cache(tmp_path, monkeypatch, shared_lods):
    manifest, store = package(tmp_path, monkeypatch)
    if shared_lods:
        for row in manifest["files"]:
            path = store / row["path"]
            path.write_bytes(b"shared LOD")
            row.update(bytes=path.stat().st_size, sha256=kit.sha(path))
    target = tmp_path / "install"
    import shutil
    shutil.copytree(store, target / kit.KIT_REL)
    tool = tmp_path / "importer.exe"
    tool.write_bytes(b"tool")
    calls = []
    def cook(command, **kwargs):
        assert kwargs["env"]["OMP_NUM_THREADS"] == "1"
        if sys.platform == "win32":
            assert kwargs["creationflags"] & kit.subprocess.BELOW_NORMAL_PRIORITY_CLASS
        calls.append(command)
        key = hashlib.sha256(b"shared LOD" if shared_lods else command[1].encode()).hexdigest()[:16]
        cache = target / "cache/content-model"
        cache.mkdir(parents=True, exist_ok=True)
        (cache / f"model-{key}.mci").write_bytes(b"recipe")
        return SimpleNamespace(returncode=0, stdout="", stderr=f"[CONTENT_COOK] key={key} cache=miss")
    kit.finish(target, manifest, tool, cook)
    cooks = 1 if shared_lods else 3
    assert len(calls) == cooks
    receipt_data = json.loads((target / "cache/content-model/industrial-cook.json").read_text())
    assert set(receipt_data["recipes"]) == {r["path"] for r in manifest["files"]}
    assert len(list((target / "cache/content-model").glob("*.mci"))) == (1 if shared_lods else 3)
    kit.finish(target, manifest, tool, cook)
    assert len(calls) == cooks
    next((target / "cache/content-model").glob("*.mci")).write_bytes(b"broken") # same-size hash mismatch
    kit.finish(target, manifest, tool, cook)
    assert len(calls) == cooks  # repair from the independently verified store
    tool.write_bytes(b"rebuilt importer")
    kit.finish(target, manifest, tool, cook)
    assert len(calls) == 2 * cooks
    # A retained receipt cannot hide a pruned recipe or an incomplete inventory.
    next((target / "cache/content-model").glob("*.mci")).unlink()
    kit.finish(target, manifest, tool, cook)
    assert len(calls) == 2 * cooks
    receipt = target / "cache/content-model/industrial-cook.json"
    partial = json.loads(receipt.read_text())
    partial["files"].pop()
    receipt.write_text(json.dumps(partial))
    kit.finish(target, manifest, tool, cook)
    assert len(calls) == 2 * cooks
    (target / kit.KIT_REL / "extra.glb").write_bytes(b"unversioned")
    with pytest.raises(ValueError, match="unpinned"):
        kit.finish(target, manifest, tool, cook)


def test_cook_failure_or_missing_output_is_fatal(tmp_path, monkeypatch):
    manifest, store = package(tmp_path, monkeypatch)
    import shutil
    target = tmp_path / "install"
    shutil.copytree(store, target / kit.KIT_REL)
    tool = tmp_path / "tool.exe"
    tool.write_bytes(b"tool")
    for rc in (0, 2):
        with pytest.raises(ValueError):
            kit.finish(target, manifest, tool, lambda *a, **kw: SimpleNamespace(returncode=rc, stdout="", stderr="no cook"))
    assert not (target / "cache/content-model/industrial-cook.json").exists()


def test_existing_importer_still_runs_ninja_dependency_check(tmp_path, monkeypatch):
    import configure_ninja as cn
    import bootstrap_worktree_build as bootstrap
    tree = tmp_path / "build-cc-tgdump"
    tree.mkdir()
    (tree / "build.ninja").touch()
    (tree / "CMakeCache.txt").touch()
    (tree / "tg_import_dump.exe").write_bytes(b"stale executable")
    monkeypatch.setattr(bootstrap, "find_cmake", lambda: "cmake")
    commands = []
    monkeypatch.setattr(cn, "under_vcvars", lambda command, env: commands.append(command) or 0)
    assert kit.build_importer(tmp_path).is_file()
    assert len(commands) == 1 and "--build" in commands[0] and "tg_import_dump" in commands[0]
    monkeypatch.setattr(cn, "under_vcvars", lambda *a: 1)
    with pytest.raises(ValueError, match="build failed"):
        kit.build_importer(tmp_path)


@pytest.mark.parametrize("stale", [(".ninja_deps",), (".ninja_deps", "CMakeCache.txt")])
def test_importer_tree_drops_dead_drive_state_before_ninja(tmp_path, monkeypatch, stale):
    """12-21: build-cc-tgdump still named F:/mc2-deps after F: became D:; ninja died 'device is not ready' and lane installs got no tree cook."""
    import bootstrap_worktree_build as bootstrap
    import configure_ninja as cn
    import provision_deps
    dead = next(c for c in "QXYZWVUTSR" if not Path(c + ":/").exists())
    tree = tmp_path / "build-cc-tgdump"
    tree.mkdir()
    for name in ("build.ninja", "CMakeCache.txt", "tg_import_dump.exe"):
        (tree / name).write_text("live")
    for name in stale:
        (tree / name).write_bytes(b"\x01\x00" + f"{dead}:/mc2-deps/ba33/installed/x64-windows/include/SDL3/SDL.h".encode() + b"\x00")
    monkeypatch.setattr(provision_deps, "provision", lambda: None)
    monkeypatch.setattr(bootstrap, "find_cmake", lambda: "cmake")
    monkeypatch.setattr(cn, "cache_cmake_args", lambda *a: ([], None))
    commands = []

    def run(command, env):
        assert not any((tree / name).exists() for name in stale)   # gone before cmake or ninja starts
        commands.append(command)
        return 0

    monkeypatch.setattr(cn, "under_vcvars", run)
    assert kit.build_importer(tmp_path).is_file()
    assert "--build" in commands[-1]
    assert len(commands) == len(stale)   # a dropped CMakeCache.txt also reconfigures


@pytest.fixture
def cook_install(tmp_path, monkeypatch):
    import shutil
    manifest, store = package(tmp_path, monkeypatch)
    target = tmp_path / "install"
    shutil.copytree(store, target / kit.KIT_REL)
    tool = tmp_path / "tool.exe"
    tool.write_bytes(b"tool")
    calls = []
    def cook(command, **kwargs):
        calls.append(command[1])
        key = hashlib.sha256(command[1].encode()).hexdigest()[:16]
        cache = target / "cache/content-model"
        cache.mkdir(parents=True, exist_ok=True)
        (cache / f"model-{key}.mci").write_bytes(command[1].encode())
        return SimpleNamespace(returncode=0, stdout=f"[CONTENT_COOK] key={key}", stderr="")
    return target, manifest, tool, cook, calls


def test_full_receipt_cannot_substitute_an_unrelated_valid_recipe(cook_install):
    target, manifest, tool, cook, calls = cook_install
    kit.finish(target, manifest, tool, cook)
    receipt = target / "cache/content-model/industrial-cook.json"
    previous = json.loads(receipt.read_text())
    original = previous["files"][0]["path"]
    cache = receipt.parent
    unrelated = cache / "model-ffffffffffffffff.mci"
    unrelated.write_bytes(b"unrelated valid recipe")
    previous["files"][0] = dict(path=unrelated.name, bytes=unrelated.stat().st_size, sha256=kit.sha(unrelated))
    receipt.write_text(json.dumps(previous))
    (cache / original).unlink()
    kit.finish(target, manifest, tool, cook)
    assert len(calls) == 3  # the original recipe is restored from the shared store
    assert (cache / original).is_file()
    assert unrelated.name not in {r["path"] for r in json.loads(receipt.read_text())["files"]}


@pytest.mark.parametrize("problem", ["absolute", "drive", "rooted", "parent", "dot", "duplicate", "junction"])
def test_kit_copy_rejects_unsafe_destinations(tmp_path, monkeypatch, problem):
    import deploy_payload as dp
    manifest, store = package(tmp_path, monkeypatch)
    rel = manifest["files"][0]["path"]
    bad = {"absolute": str(store / rel), "drive": "C:relative.glb", "rooted": "\\root.glb",
           "parent": "data/../file.glb", "dot": "./file.glb"}
    if problem in bad:
        manifest["files"][0]["path"] = bad[problem]
    elif problem == "duplicate":
        row = dict(manifest["files"][0], path=rel.upper())
        manifest["files"].append(row)
    else:
        import subprocess
        target = tmp_path / "target"
        outside = tmp_path / "outside"
        target.mkdir()
        outside.mkdir()
        if sys.platform == "win32":
            # Windows junctions require no symlink privilege.
            result = subprocess.run(["cmd", "/c", "mklink", "/J", str(target / "mods"), str(outside)],
                                    capture_output=True, **kit.console_child.child_kwargs(redirected=True))
            assert result.returncode == 0
        else:
            (target / "mods").symlink_to(outside, target_is_directory=True)
        monkeypatch.setattr(dp, "ensure_terrain_materials", lambda *a: {})
        monkeypatch.setattr(dp, "ensure_engine_normal_cooks", lambda *a: None)
        with pytest.raises(ValueError, match="unsafe"):
            dp.deploy([(str(store / rel), (kit.KIT_REL / rel).as_posix(), "kit")], target, False)
        assert list(outside.iterdir()) == []
        return
    with pytest.raises(ValueError, match="unsafe|duplicate"):
        kit.checked_files(store, manifest["files"])


def test_input_mutation_during_cook_prevents_receipt(cook_install):
    target, manifest, tool, cook, calls = cook_install
    def mutate(command, **kwargs):
        result = cook(command, **kwargs)
        (target / kit.KIT_REL / manifest["files"][0]["path"]).write_bytes(b"changed")
        return result
    with pytest.raises(ValueError, match="missing/mismatched"):
        kit.finish(target, manifest, tool, mutate)
    assert not (target / "cache/content-model/industrial-cook.json").exists()


def test_retained_and_cross_install_reuse_isolated_outputs(cook_install):
    import os
    import shutil
    target, manifest, tool, cook, calls = cook_install
    kit.finish(target, manifest, tool, cook)
    count = len(calls)
    def no_cook(*a, **kw):
        pytest.fail("unchanged package cooked")
    kit.finish(target, manifest, tool, no_cook)
    other = target.with_name("other")
    shutil.copytree(target / kit.KIT_REL, other / kit.KIT_REL)
    kit.finish(other, manifest, tool, no_cook)
    recipe = next((other / "cache/content-model").glob("*.mci"))
    original = recipe.read_bytes()
    assert recipe.stat().st_nlink >= 2
    # Runtime publication replaces directory entries; receipts remain private.
    replacement = recipe.with_suffix(".tmp")
    replacement.write_bytes(b"lane write")
    recipe.unlink()
    os.replace(replacement, recipe)
    assert next((target / "cache/content-model").glob(recipe.name)).read_bytes() == original
    assert len(calls) == count
    assert not (other / "cache/content-model/industrial-cook.json").samefile(
        target / "cache/content-model/industrial-cook.json")


def test_changed_package_is_recooked(cook_install):
    target, manifest, tool, cook, calls = cook_install
    kit.finish(target, manifest, tool, cook)
    row = manifest["files"][0]
    path = target / kit.KIT_REL / row["path"]
    path.write_bytes(b"changed asset")
    row.update(bytes=path.stat().st_size, sha256=kit.sha(path))
    kit.finish(target, manifest, tool, cook)
    assert len(calls) == 4  # only the changed model recooks


def test_second_full_payload_deploy_copies_nothing_and_cooks_nothing(cook_install, monkeypatch):
    import deploy_payload as dp
    target, manifest, tool, cook, calls = cook_install
    monkeypatch.setattr(dp, 'ensure_terrain_materials', lambda *a: {})
    monkeypatch.setattr(dp, 'ensure_engine_normal_cooks', lambda *a: None)
    items = [(str(target.parent / "store" / row["path"]),
              (kit.KIT_REL / row["path"]).as_posix(), "kit") for row in manifest["files"]]
    dp.deploy(items, str(target), False)
    kit.finish(target, manifest, tool, cook)
    count = len(calls)
    monkeypatch.setattr(dp.shutil, 'copyfile', lambda *a, **kw: pytest.fail('unchanged payload copied'))
    dp.deploy(items, str(target), False)
    kit.finish(target, manifest, tool, lambda *a, **kw: pytest.fail('unchanged payload cooked'))
    assert len(calls) == count


def test_recook_detaches_shared_outputs_before_in_place_writes(cook_install):
    target, manifest, tool, cook, calls = cook_install
    kit.finish(target, manifest, tool, cook)
    recipe = next((target / 'cache/content-model').glob('*.mci'))
    shared = next(kit.cook_cache_root().glob('models/*/*/' + recipe.name))
    recipe.unlink()
    kit.finish(target, manifest, tool, cook)  # restored from the shared cache as a link
    assert recipe.samefile(shared)
    before = shared.read_bytes()
    row = manifest["files"][0]
    path = target / kit.KIT_REL / row["path"]
    path.write_bytes(b"changed")
    row.update(bytes=path.stat().st_size, sha256=kit.sha(path))
    kit.finish(target, manifest, tool, cook)
    assert shared.read_bytes() == before


def test_recipe_evicted_by_a_later_write_in_the_same_cook_is_restored(cook_install, monkeypatch):
    # A full native cache (LRU by mtime, hits never refreshed) can evict a recipe this cook already got (W138b laptop gate).
    target, manifest, tool, cook, calls = cook_install
    class Sequential:
        def __init__(self, **kwargs): pass
        def __enter__(self): return self
        def __exit__(self, *exc): return False
        map = staticmethod(map)
    monkeypatch.setattr(kit, "ThreadPoolExecutor", Sequential)
    cache = target / "cache/content-model"
    def evicting(command, **kwargs):
        result = cook(command, **kwargs)
        if len(calls) == 2:   # the second model's write sweeps the first model's recipe
            (cache / f"model-{hashlib.sha256(calls[0].encode()).hexdigest()[:16]}.mci").unlink()
        return result
    kit.finish(target, manifest, tool, evicting)
    assert len(calls) == 3   # the evicted recipe is relinked from the shared cook cache, not cooked again
    rows = json.loads((cache / "industrial-cook.json").read_text())["files"]
    assert len(rows) == 3 and all((cache / r["path"]).is_file() for r in rows)


def test_stock_receipt_retained_and_corruption_removes_stamp(tmp_path, monkeypatch):
    path = tmp_path / "data/tgl/test.ktx2"
    path.parent.mkdir(parents=True)
    path.write_bytes(b"hello")
    inventory = {"sha256": {}, "cooked_sha256": {"data/tgl/test.ktx2": kit.sha(path)}}
    assert kit.reconcile_stock_textures(tmp_path, inventory) == 1
    stamp = Path(str(path) + ".cookstamp")
    assert stamp.read_text().strip() == "mc2-stock-v1 a430d84680aabd0b"
    before = stamp.stat().st_mtime_ns
    monkeypatch.setattr(kit, "stock_fnv", lambda *a: pytest.fail("retained stock rehashed with FNV"))
    assert kit.reconcile_stock_textures(tmp_path, inventory) == 1
    assert stamp.stat().st_mtime_ns == before
    path.write_bytes(b"wrong")
    assert kit.reconcile_stock_textures(tmp_path, inventory) == 0
    assert not stamp.exists()


def test_ref_root_reroots_only_the_reference_store(monkeypatch):
    monkeypatch.delenv("MC2_REF_ROOT", raising=False)
    assert kit.ref_path("E:/mc2-ref/packages/k") == "E:/mc2-ref/packages/k"
    monkeypatch.setenv("MC2_REF_ROOT", r"C:\mc2gate\ref")
    assert kit.ref_path(r"E:\mc2-ref\packages\k") == "C:/mc2gate/ref/packages/k"
    assert kit.ref_path("E:/mc2-refx/k") == "E:/mc2-refx/k"
    assert kit.ref_path("D:/store/k") == "D:/store/k"


@pytest.mark.parametrize("source", ["configured", "windows", "linux", "serial"])
def test_jobs_limit_sources(tmp_path, monkeypatch, source):
    monkeypatch.delenv("MC2_JOBS_FILE", raising=False)
    monkeypatch.delenv("JOBS", raising=False)
    config = tmp_path / "JOBS"
    if source in ("configured", "windows"):
        config.write_text("3\n")
    if source == "configured":
        monkeypatch.setenv("MC2_JOBS_FILE", str(config))
    else:
        def default_path(value):
            assert value == "A:/Games/mc2-ops/JOBS"
            return config
        monkeypatch.setattr(kit, "Path", default_path)
    if source == "linux":
        monkeypatch.setenv("JOBS", "2")
    assert kit.jobs_limit() == dict(configured=3, windows=3, linux=2, serial=1)[source]


def test_cook_cache_root_follows_the_gate_e_root(monkeypatch):
    # The farm laptop has no E: drive (W138d laptop gate: deploy failed "device is not ready: E:\mc2-cook-cache").
    monkeypatch.delenv("MC2_COOK_CACHE", raising=False)
    monkeypatch.delenv("MC2_GATE_EROOT", raising=False)
    assert kit.cook_cache_root() == Path("A:/mc2-cook-cache")
    monkeypatch.setenv("MC2_GATE_EROOT", "C:/mc2gate/drv/E/")
    assert kit.cook_cache_root() == Path("C:/mc2gate/drv/E/mc2-cook-cache")
    monkeypatch.setenv("MC2_COOK_CACHE", "D:/cc")
    assert kit.cook_cache_root() == Path("D:/cc")


def _flaky_replace(monkeypatch, failures):
    real = kit.os.replace
    calls = {"n": 0}

    def replace(src, dst):
        calls["n"] += 1
        if failures is None or calls["n"] <= failures:
            raise PermissionError("held by another deploy")
        return real(src, dst)

    monkeypatch.setattr(kit.os, "replace", replace)
    monkeypatch.setattr(kit.time, "sleep", lambda _s: None)
    return calls


@pytest.mark.parametrize("make", [
    lambda p: kit.HashReceipts(p),
    lambda p: kit.InodeSums(p),
])
def test_receipt_save_retries_a_held_replace(tmp_path, monkeypatch, make):
    table = make(tmp_path / "t.json")
    table.rows["k"] = [1, 2, "v"]
    table.dirty = True
    calls = _flaky_replace(monkeypatch, 3)
    table.save(merge=True) if isinstance(table, kit.HashReceipts) else table.save()
    assert json.loads((tmp_path / "t.json").read_text())["k"] == [1, 2, "v"]
    assert calls["n"] == 4
    assert not list(tmp_path.glob("*.tmp"))


@pytest.mark.parametrize("make", [
    lambda p: kit.HashReceipts(p),
    lambda p: kit.InodeSums(p),
])
def test_receipt_save_skips_when_replace_never_succeeds(tmp_path, monkeypatch, make, capsys):
    table = make(tmp_path / "t.json")
    table.rows["k"] = [1, 2, "v"]
    table.dirty = True
    _flaky_replace(monkeypatch, None)
    table.save(merge=True) if isinstance(table, kit.HashReceipts) else table.save()
    assert not (tmp_path / "t.json").exists()
    assert not list(tmp_path.glob("*.tmp"))
    assert "receipt" in capsys.readouterr().out.lower()


@pytest.mark.parametrize("failure", [None, "cook", "oversize"])
def test_loose_tree_lods_use_native_cache_without_claiming_other_files(tmp_path, monkeypatch, capsys, failure):
    monkeypatch.setattr(kit, "MODEL_RECIPE_MAX_BYTES", 1 << 20)   # the oversize case writes one byte more, and all of them reach the drive
    root = tmp_path / "data/model_overrides"
    root.mkdir(parents=True)
    for rel in ("tree.glb", "lod.glb", "unrelated.glb", "detail.ktx2"):
        (root / rel).write_bytes(rel.encode())
    (root / "models.json").write_text(json.dumps(dict(overrides=[dict(
        replaces="tree:palm", source="tree.glb", materials={"version": 2},
        lods=[dict(source="lod.glb")]), dict(replaces="building:other", source="unrelated.glb")])) )
    tool = tmp_path / "tool.exe"
    tool.write_bytes(b"tool")
    calls = []
    def cook(command, **kwargs):
        calls.append(command)
        if failure and command[1].endswith("tree.glb"):
            if failure == "cook":
                return SimpleNamespace(returncode=1, stdout="", stderr="broken tree")
        assert command[2:] == ["--no-ground", "--static-prop"]
        key = hashlib.sha256(command[1].encode()).hexdigest()[:16]
        cache = tmp_path / "cache/content-model"
        (cache / f"model-{key}.mci").write_bytes(b"recipe")
        if failure == "oversize" and command[1].endswith("tree.glb"):
            with (cache / f"model-{key}.mci").open("wb") as stream:
                stream.truncate(kit.MODEL_RECIPE_MAX_BYTES + 1)
        return SimpleNamespace(returncode=0, stdout=f"[CONTENT_COOK] key={key}", stderr="")
    for _ in range(1 if failure else 2):
        kit.finish_trees(tmp_path, tool, cook)
    assert len(calls) == 2
    receipt = json.loads((tmp_path / "cache/content-model/trees-cook.json").read_text())
    assert set(receipt["recipes"]) == ({"lod.glb"} if failure else {"tree.glb", "lod.glb"})
    out = capsys.readouterr().out
    assert "pinned tree models verified" in out
    if failure:
        assert "WARN: tree model cook skipped" in out
    assert not (tmp_path / "cache/content-model/vehicle-cook.json").exists()
    (root / "models.json").write_text(json.dumps(dict(overrides=[dict(
        replaces="tree:palm", source="../escape.glb", materials={"version": 2})])))
    with pytest.raises(ValueError, match="unsafe"):
        kit.finish_trees(tmp_path, tool, cook)


def test_recipe_reader_cap_matches_native_reader(tmp_path, monkeypatch):
    assert kit.MODEL_RECIPE_MAX_BYTES == 512 << 20
    source = (Path(__file__).resolve().parents[2] / "mclib/content_ir.cpp").read_text()
    assert 'kind{"model-", ".mci", 4096, 512ull << 20}' in source
    monkeypatch.setattr(kit, "MODEL_RECIPE_MAX_BYTES", 1 << 20)   # truncate() writes every byte here: at the real cap this file was 512 MB
    path = tmp_path / "large.mci"
    with path.open("wb") as stream:
        stream.truncate(kit.MODEL_RECIPE_MAX_BYTES + 1)
    with pytest.raises(ValueError, match="exceeds reader cap"):
        kit._model_row(path)


def test_blob_collector_cannot_delete_a_blob_between_publication_and_its_first_link(cook_install, monkeypatch):
    """Astra #24: deploy A published a blob (one link), deploy B's gc_blobs saw nlink 1 and deleted it before A linked it, and A's
    link and fallback copy both failed. Publication plus first link and the collector's check plus unlink share one lock."""
    import threading
    target, manifest, tool, cook, calls = cook_install
    cache_root = kit.cook_cache_root()
    real = kit._link_or_copy
    raced = []

    def link_after_a_concurrent_gc(src, dst):
        if Path(src).parent.name == "blobs" and not raced:
            gc = threading.Thread(target=kit.prune_cook_cache, args=(cache_root / "models", "none"), kwargs=dict(cap=1 << 60))
            gc.start()
            gc.join(timeout=1.0)   # unlocked: the collector finishes here and deletes the fresh blob
            raced.append(gc)
        return real(src, dst)

    monkeypatch.setattr(kit, "_link_or_copy", link_after_a_concurrent_gc)
    kit.finish(target, manifest, tool, cook)
    for gc in raced:
        gc.join(timeout=30)
        assert not gc.is_alive()
    assert raced
    blobs = list((cache_root / "blobs").glob("*.mci"))
    assert blobs and all(b.stat().st_nlink >= 2 for b in blobs)
