"""Release validation rejects stale runtime files and missing baked shaders."""
from pathlib import Path
import hashlib
import re
import subprocess
import sys
import zipfile
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import test_release_zip_install as release
import release_notes_table


@pytest.mark.parametrize(("descendant", "changed", "accepted"), [
    (True, b"scripts/test_release_zip_install.py\0scripts/tests/test_release_payload.py\0", True),
    (False, b"scripts/test_release_zip_install.py\0", False),
    (True, b"scripts/release_incremental.py\0", False),
    (True, b"scripts/run-mc2-linux.sh\0", False),
    (True, b"tests/unit/test_game_rules.cpp\0", False),
    (True, b"scripts/tests/test_payload.py\0data/prefs.cfg\0", False),
    (True, b"shaders/vulkan/water.frag\0scripts/tests/test_water.py\0", False),
])
def test_binary_head_exception_only_allows_descendant_verifier_edits(
    monkeypatch, descendant, changed, accepted
):
    sha, head = "a" * 12, "b" * 40
    monkeypatch.setattr(release.exe_fingerprint, "extract",
                        lambda exe: {"present": True, "dirty": False, "sha": sha})
    calls = []

    def git_output(launch, argv, **kwargs):
        calls.append(argv)
        if argv == ["git", "rev-parse", "HEAD"]:
            return head
        if argv == ["git", "merge-base", "--is-ancestor", sha, head]:
            if not descendant:
                raise subprocess.CalledProcessError(1, argv)
            return b""
        assert argv == ["git", "diff", "--no-renames", "--name-only", "-z", sha, head, "--"]
        return changed

    monkeypatch.setattr(release.console_child, "run_console", git_output)
    assert (release.verify_binary_head(Path("mc2.exe")) is None) == accepted
    assert len(calls) == (3 if descendant else 2)


def test_first_launch_stays_at_the_menu(tmp_path, monkeypatch):
    from smoke_lib import child_registry, host_lease, nofocus

    exe = tmp_path / "mc2.exe"
    exe.touch()
    class FakeProcess:
        pid = 123456

        def poll(self):
            return 0

        def __enter__(self):
            return self

        def __exit__(self, *args):
            pass

        def terminate(self):
            pytest.fail("fake game already exited")

        kill = terminate

    def popen(command, *, env, stdout, **kwargs):
        assert command == [str(exe)]
        assert not {"MC2_BOOT_TO_BAY", "MC2_BOOT_TO_MISSION", "MC2_SMOKE_MODE"} & env.keys()
        assert env["MC2_WINDOW_OFFSCREEN"] == "1"
        stdout.write(f"[BUILD_FINGERPRINT v1]\n{release.MENU_READY}\n")
        (tmp_path / "options.cfg").write_bytes(b"UseNonWeaponEffects= TRUE\n")
        return FakeProcess()

    (tmp_path / "hiprefs.cfg").write_bytes(b"UseNonWeaponEffects= FALSE\n")
    monkeypatch.setattr(host_lease, "ensure_held", lambda stage, **k: None)
    monkeypatch.setattr(host_lease, "release", lambda: None)
    monkeypatch.setattr(host_lease, "held_device", lambda: None)
    monkeypatch.setattr(host_lease, "pin_device", lambda device: device)
    monkeypatch.setattr(host_lease, "frame_jobs_workers", lambda: None)
    monkeypatch.setattr(host_lease, "apply_affinity", lambda proc: None)
    monkeypatch.setattr(host_lease, "_records", lambda: [])
    monkeypatch.setattr(nofocus, "_vet_engine_exe", lambda argv: None)
    monkeypatch.setattr(nofocus.subprocess, "Popen", popen)
    monkeypatch.setattr(child_registry, "REGISTRY_DIR", tmp_path / "registry")
    monkeypatch.setattr(child_registry, "process_create_time", lambda pid: None)
    env = dict(MC2_BOOT_TO_BAY="1", MC2_BOOT_TO_MISSION="mc2_01", MC2_SMOKE_MODE="1",
               MC2_SAVE_DIR=str(tmp_path / "saves"))
    assert release.first_launch_menu(exe, tmp_path / "launch.log", env) is None
    assert child_registry.read_record(FakeProcess.pid)["exe"] == child_registry._norm(exe)


def test_linked_checkout_uses_main_drive_registry(tmp_path):
    from smoke_lib import child_registry

    main_git = tmp_path / "main/.git"
    (tmp_path / ".git").write_text(f"gitdir: {main_git}/worktrees/lane\n")
    assert child_registry.default_registry_dir(tmp_path, "win32") == (
        Path(main_git.anchor) / "Games/mc2-opengl/.smoke_children"
    )


@pytest.mark.parametrize(("live", "presents", "gap", "valid"), [
    (1, 83, 674, True), (0, 83, 674, False), (1, 19, 674, False), (1, 83, 2001, False),
])
def test_loading_screen_checks_mission_summary(live, presents, gap, valid):
    marker = "[LOAD_PRESENT v1]"
    startup = f"{marker} live=1 presents=1 max_gap_ms=3000 phase=startup_first_frame\n"
    mission = (f"12.0 {marker} live={live} presents={presents} max_gap_ms={gap} phase=gpu_finalize_ready\n"
               "12.0 [LOAD_PHASES v1] total=4000ms\n")
    assert (release.loading_screen_problem(startup + mission + startup) is None) == valid
    assert release.loading_screen_problem(startup)


def test_release_notes_table_reads_zip_sizes(tmp_path, monkeypatch, capsys):
    for name, size in (("mc2-base-pt2.zip", 1_250_000), ("mc2-campaigns-pt1.zip", 10_000_000)):
        with (tmp_path / name).open("wb") as stream:
            stream.truncate(size)
    monkeypatch.setattr(sys, "argv", ["release_notes_table.py", "--zip-dir", str(tmp_path)])
    release_notes_table.main()
    output = capsys.readouterr().out
    assert "| mc2-base-pt2.zip | 1.2 MB | Required |" in output
    assert "| mc2-campaigns-pt1.zip | 10.0 MB | Optional |" in output
    assert "2 zips, about 0.0 GB" in output


def test_base_only_cli_uses_release_sums_and_skips_campaigns(tmp_path, monkeypatch):
    base = tmp_path / "mc2-base-pt1.zip"
    with zipfile.ZipFile(base, "w") as archive:
        for name in release.ARCHIVE_LICENSE_FILES:
            archive.writestr(name, "notice")
    (tmp_path / "mc2-campaigns-pt1.zip").write_bytes(b"not a zip")
    (tmp_path / "SHA256SUMS.txt").write_text(
        f"{release.sha256_file(base)} *{base.name}\n{'0' * 64} *mc2-campaigns-pt2.zip\n"
    )
    builds = []
    monkeypatch.setattr(release, "verify_tree", lambda root, engine_build=None: builds.append(engine_build) or [])
    monkeypatch.setattr(sys, "argv", ["verifier", "--base-only", "--no-smoke", "--zip-dir", str(tmp_path)])
    release.main()
    assert builds == [None]   # no build tree is assumed: the farm's release-proof copy has none
    assert (tmp_path / release.MANIFEST_NAME).is_file()
    with base.open("ab") as stream:
        stream.write(b"tampered")
    with pytest.raises(SystemExit, match="1"):
        release.main()


@pytest.mark.parametrize("menu_rc,lite_rc", [(1, 0), (0, 3)])
def test_stock_lite_reports_its_own_exit_code(tmp_path, monkeypatch, capsys, menu_rc, lite_rc):
    _, args = _base_only_world(tmp_path, monkeypatch)
    codes = {"--via-menu": menu_rc, "--lite": lite_rc}
    monkeypatch.setattr(release, "run_smoke", lambda exe, out, mode, duration, **kw: codes[mode])
    assert release.run_stock_smokes(tmp_path / "mc2.exe", tmp_path, args, bundled_campaigns=False) == (menu_rc or lite_rc)
    log = capsys.readouterr().out
    assert f"--via-menu smoke exited {menu_rc}" in log
    assert f"--lite smoke exited {lite_rc}" in log


def test_first_launch_requires_ready_menu_and_normalized_factory_prefs(tmp_path):
    fingerprint = "[BUILD_FINGERPRINT v1]"
    ready = fingerprint + "\n" + release.MENU_READY
    key = b"b UseNonWeaponEffects ="
    for factory, tier in (("minprefs.cfg", b"low"), ("hiprefs.cfg", b"high")):
        seed = (tier + b"\r\n" + key + b" false\r\n")
        (tmp_path / factory).write_bytes(seed)
        options = tmp_path / "options.cfg"
        options.write_bytes(tier + b"\r\n" + key + b" TRUE\r\n")
        assert release.first_launch_problem(tmp_path, ready) is None
        assert release.first_launch_problem(tmp_path, fingerprint)
        options.write_bytes(seed)
        assert release.first_launch_problem(tmp_path, ready)


def test_dll_allowlist_rejects_unreviewed_files(tmp_path):
    (tmp_path / 'glew32.dll').touch()
    failures = release.verify_tree(tmp_path)
    assert any('unreviewed DLL: glew32.dll' in f for f in failures)
    assert any('SDL3.dll' in f for f in failures)


def _manifest(shaders, **blobs):
    rows = "".join(f"{hashlib.sha256(data).hexdigest()}  {name}\n" for name, data in blobs.items())
    (shaders / "SPV-MANIFEST.txt").write_text(rows, encoding="utf-8")


def _shader_failures(root):
    return [f for f in release.verify_tree(root) if ("shaders/vulkan" in f or "SPV-MANIFEST" in f) and release.PIPELINE_SEED not in f]   # the seed has its own tests


def test_source_shaders_cannot_replace_baked_spirv(tmp_path):
    shaders = tmp_path / 'shaders/vulkan'
    shaders.mkdir(parents=True)
    (shaders / 'test.vert').write_text('source')
    (shaders / 'test.frag').write_text('source')
    (shaders / 'test.vert.spv').touch()
    assert _shader_failures(tmp_path)          # no manifest: the expected shader list is unknown
    _manifest(shaders, **{"test.vert.spv": b"\x03\x02\x23\x07"})
    assert any("missing or empty" in f for f in _shader_failures(tmp_path))
    (shaders / 'test.vert.spv').write_bytes(b'\x03\x02\x23\x07')
    assert not _shader_failures(tmp_path)


def test_one_surviving_spirv_does_not_satisfy_the_shader_inventory(tmp_path):
    shaders = tmp_path / 'shaders/vulkan'
    shaders.mkdir(parents=True)
    _manifest(shaders, **{"a.vert.spv": b"aaaa", "b.frag.spv": b"bbbb"})
    (shaders / 'a.vert.spv').write_bytes(b"aaaa")
    assert any("b.frag.spv missing or empty" in f for f in _shader_failures(tmp_path))
    (shaders / 'b.frag.spv').write_bytes(b"xxxx")
    assert any("b.frag.spv differs" in f for f in _shader_failures(tmp_path))
    (shaders / 'b.frag.spv').write_bytes(b"bbbb")
    assert not _shader_failures(tmp_path)


def test_a_missing_last_part_listed_in_sha256sums_is_reported(tmp_path):
    (tmp_path / "mc2-base-pt1.zip").write_bytes(b"x")
    (tmp_path / "SHA256SUMS.txt").write_text("0 *mc2-base-pt1.zip\n0 *mc2-base-pt2.zip\n0 *mc2-campaigns-pt1.zip\n")
    assert release.missing_parts(tmp_path) == ["mc2-base-pt2.zip", "mc2-campaigns-pt1.zip"]
    (tmp_path / "SHA256SUMS.txt").unlink()
    assert release.missing_parts(tmp_path)    # no list at all fails closed


def test_retired_launcher_is_rejected(tmp_path):
    names = ('mc2-launcher.exe', 'run-mc2.bat', 'run-with-log.bat')
    for name in names:
        (tmp_path / name).touch()
    failures = release.verify_tree(tmp_path)
    assert all(any(name in f and 'must not ship' in f for f in failures) for name in names)


def test_install_guide_lists_split_archives_and_counts_overlays_once(tmp_path):
    for name in ('mc2-base-pt1.zip', 'mc2-base-pt2.zip'):
        with zipfile.ZipFile(tmp_path / name, 'w', zipfile.ZIP_DEFLATED) as archive:
            archive.writestr('shared.bin', bytes(60_000_000))
    guide = tmp_path / 'INSTALL.txt'
    template = Path(__file__).resolve().parents[2] / 'release' / 'INSTALL.txt'
    release.write_install_guide(tmp_path, template, guide)
    text = guide.read_text(encoding='utf-8')
    assert 'all 2 base zips (required), any campaign zips you want (optional)' in text
    assert 'mc2-base-pt2.zip' in text
    assert '0.1 GB extracted' in text
    assert '@ZIP_LIST@' not in text


def test_personal_configs_and_backups_are_rejected(tmp_path):
    for name in ('options.cfg', 'h2prefs.cfg', 'mc2-launcher.exe.bak', 'harness_x.txt'):
        (tmp_path / name).touch()
    failures = release.verify_tree(tmp_path)
    assert all(any(name in f for f in failures) for name in
               ('options.cfg', 'h2prefs.cfg', 'mc2-launcher.exe.bak', 'harness_x.txt'))


def test_each_archive_requires_licenses(tmp_path):
    archive = tmp_path / 'engine.zip'
    with zipfile.ZipFile(archive, 'w') as zf:
        zf.writestr('mc2.exe', b'exe')
    with pytest.raises(ValueError, match='missing license.txt'):
        release.extract_zip(archive, tmp_path / 'install', 'engine')


def test_archive_cannot_escape_empty_install(tmp_path):
    archive = tmp_path / 'engine.zip'
    with zipfile.ZipFile(archive, 'w') as zf:
        for name in (*release.ARCHIVE_LICENSE_FILES, '../escape.txt'):
            zf.writestr(name, b'content')
    with pytest.raises(ValueError, match='unsafe archive path'):
        release.extract_zip(archive, tmp_path / 'install', 'engine')
    assert not (tmp_path / 'escape.txt').exists()


def test_all_shipped_exes_have_satisfied_imports(tmp_path, monkeypatch):
    (tmp_path / "mc2.exe").touch()
    (tmp_path / "Mission Editor.exe").touch()
    monkeypatch.setattr(release, "_pe_imports",
                        lambda path: {"mfc140.dll"} if path.endswith("Mission Editor.exe") else {"vulkan-1.dll"})
    assert release.verify_exe_imports(tmp_path) == ["Mission Editor.exe: runtime DLL not in the zip: mfc140.dll"]
    (tmp_path / "mfc140.dll").touch()
    assert release.verify_exe_imports(tmp_path) == []


@pytest.mark.parametrize("satellite", ["msvcp140_2.dll", "concrt140.dll", "mfc140u.dll", "vcruntime140_threads.dll",
                                       "vcomp140.dll", "vccorlib140.dll"])
def test_vc_runtime_satellites_must_ship_even_when_the_build_machine_has_them(tmp_path, monkeypatch, satellite):
    """Visual Studio puts these in the packaging machine's System32; a clean PC has none of them."""
    (tmp_path / "mc2.exe").touch()
    monkeypatch.setattr(release, "_pe_imports", lambda path: {satellite, "kernel32.dll"})
    assert release.verify_exe_imports(tmp_path) == [f"mc2.exe: runtime DLL not in the zip: {satellite}"]
    (tmp_path / satellite).touch()
    assert release.verify_exe_imports(tmp_path) == []


def test_imports_are_walked_through_shipped_dlls_and_unknown_dlls_fail(tmp_path, monkeypatch):
    graph = {"mc2.exe": {"SDL3.dll", "KERNEL32.dll", "api-ms-win-crt-heap-l1-1-0.dll"},
             "SDL3.dll": {"msvcp140_2.dll", "setupapi.dll"}, "msvcp140_2.dll": {"vcruntime140.dll"},
             "crashpad_handler.exe": {"dbgcore.dll"}}
    (tmp_path / "bin").mkdir()
    for name in ("mc2.exe", "SDL3.dll", "crashpad_handler.exe"):
        (tmp_path / name).touch()
    monkeypatch.setattr(release, "_pe_imports", lambda path: graph.get(Path(path).name, set()))
    assert release.verify_exe_imports(tmp_path) == [
        "SDL3.dll: runtime DLL not in the zip: msvcp140_2.dll", "crashpad_handler.exe: missing import dbgcore.dll"]
    (tmp_path / "msvcp140_2.dll").touch()
    assert release.verify_exe_imports(tmp_path) == [
        "crashpad_handler.exe: missing import dbgcore.dll", "msvcp140_2.dll: runtime DLL not in the zip: vcruntime140.dll"]


def test_release_smoke_path_is_system32_only(monkeypatch):
    monkeypatch.setattr(release.sys, "platform", "win32")
    monkeypatch.setenv("SystemRoot", "C:/Windows")
    assert Path(release.clean_pc_path()) == Path("C:/Windows/System32")


def test_player_guides_match_packager_zip_list(tmp_path):
    script = (release.REPO_ROOT / "scripts/build_release.sh").read_text(encoding="utf-8")
    # The script no longer cuts named zips: every archive comes from the part packer, whose stems the verifier knows.
    assert not re.search(r'\bz "\$OUTDIR/', script)
    assert 'release_packer.py" base' in script and 'release_packer.py" guides' in script
    assert 'release_packer.py" sums' in script and 'check_release_docs.py" --zip-dir' in script
    assert release.BASE_STEM == "mc2-base" and release.CAMPAIGN_STEM == "mc2-campaigns"
    assert '"mc2-campaigns"' in (release.REPO_ROOT / "tools/import_campaign.py").read_text(encoding="utf-8")
    packed = {"mc2-base-pt1.zip", "mc2-base-pt2.zip", "mc2-campaigns-pt1.zip", "mc2-campaigns-pt2.zip"}
    for name in packed:
        with zipfile.ZipFile(tmp_path / name, "w"):
            pass
    for name in ("INSTALL.txt", "RELEASE_README.md"):
        output = tmp_path / name
        release.write_install_guide(tmp_path, release.REPO_ROOT / "release" / name, output)
        guide_text = re.sub(r"(?m)^.*Expand-Archive.*$", "", output.read_text(encoding="utf-8"))   # the PowerShell example names one zip again
        listed = re.findall(r"mc2-[\w-]+\.zip", guide_text)
        assert set(listed) == packed
        assert len(listed) == len(packed)


def test_release_requires_baked_shaders(tmp_path, monkeypatch):
    monkeypatch.setattr(release, "_pe_imports", lambda path: set())
    monkeypatch.setattr(release.pe_icon, "icon_sizes", lambda path: [16, 256])   # the fixture exes are empty files
    for name in release.REQUIRED_FILES + release.REQUIRED_DLLS:
        path = tmp_path / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.touch()
    (tmp_path / release.PIPELINE_SEED).write_bytes(
        release.SEED_HEADER.pack(release.SEED_MAGIC, release.SEED_VERSION, 1, 0, 0, 1) + b"\0" * 8)   # valid header, no shader records
    for name in release.REQUIRED_DIRS:
        (tmp_path / name).mkdir(exist_ok=True)
        (tmp_path / name / "fixture").touch()
    (tmp_path / "data/missions").mkdir()
    (tmp_path / "shaders/test.vert").touch()
    (tmp_path / "shaders/test.frag").touch()
    monkeypatch.setattr(release.release_packer, "engine_uses_sand_layer", lambda: False)   # the sand layer check has its own tests
    monkeypatch.setattr(release.release_packer, "ui_remaster_pins", lambda: {})   # so does the loading-screen remaster
    monkeypatch.setattr(release.make_pipeline_seed, "exe_def_candidates", lambda exe, shaders: {1})   # and the seed build id
    assert release.verify_tree(tmp_path) == [
        "shaders/vulkan/SPV-MANIFEST.txt missing: the build's shader list is unknown"]
    (tmp_path / "shaders/vulkan").mkdir(exist_ok=True)
    (tmp_path / "shaders/vulkan/test.vert.spv").write_bytes(b"\x03\x02\x23\x07")
    _manifest(tmp_path / "shaders/vulkan", **{"test.vert.spv": b"\x03\x02\x23\x07"})
    assert release.verify_tree(tmp_path) == []
    (tmp_path / "test.fst").touch()
    assert release.verify_tree(tmp_path) == ["Root FST duplicates stock pak: test.fst"]
    (tmp_path / "test.fst").unlink()
    (tmp_path / "glew32.dll").touch()
    assert release.verify_tree(tmp_path) == ["unreviewed DLL: glew32.dll"]
    (tmp_path / "glew32.dll").unlink()
    (tmp_path / "SDL3.dll").unlink()
    assert release.verify_tree(tmp_path) == ["required DLL missing: SDL3.dll"]
    (tmp_path / "SDL3.dll").touch()
    (tmp_path / "prefs.cfg").unlink()
    assert release.verify_tree(tmp_path) == ["required file missing: prefs.cfg"]


def test_no_member_ships_in_two_zips(tmp_path):
    for name, members in {"a.zip": ["paks/sound.mc2pak", "license.txt", "licenses/zstd.txt"],
                          "b.zip": ["mods/x/mod.json", "license.txt", "licenses/zstd.txt"]}.items():
        with zipfile.ZipFile(tmp_path / name, "w") as package:
            for member in members:
                package.writestr(member, "x")
    assert release.cross_zip_duplicates(tmp_path) == {}
    with zipfile.ZipFile(tmp_path / "b.zip", "a") as package:
        package.writestr("Paks/Sound.mc2pak", "x")
    assert release.cross_zip_duplicates(tmp_path) == {"paks/sound.mc2pak": ["a.zip", "b.zip"]}


def _base_only_world(tmp_path, monkeypatch, tree_failures=()):
    """Two zip names, extraction recorded, smokes recorded."""
    calls = {"extract": [], "smoke": []}
    monkeypatch.setattr(release, "extract_zip", lambda zip_path, dest, label: calls["extract"].append((zip_path.name, dest)) or [])
    monkeypatch.setattr(release, "verify_tree", lambda root, engine_build=None: list(tree_failures))
    monkeypatch.setattr(release, "run_smoke", lambda exe, out, mode, dur, **kw: calls["smoke"].append((mode, kw)) or 0)
    args = type("Args", (), dict(first_run=False, no_smoke=False, duration=1, keep_install=False, engine_build=None))()
    return calls, args


def test_base_only_install_smokes_the_stock_menu_and_missions_without_the_optional_parts(tmp_path, monkeypatch):
    calls, args = _base_only_world(tmp_path, monkeypatch)
    for name in ("mc2-base-pt1.zip", "mc2-base-pt2.zip", "mc2-campaigns-pt1.zip"):
        (tmp_path / name).touch()
    base = [row for row in release.archive_order(tmp_path) if row[1]]
    assert [row[0] for row in base] == ["mc2-base-pt1.zip", "mc2-base-pt2.zip"]
    release.check_base_only(tmp_path, base, tmp_path, args)
    assert [name for name, _ in calls["extract"]] == ["mc2-base-pt1.zip", "mc2-base-pt2.zip"]
    assert calls["smoke"] == [("--via-menu", {"first_run": False, "bundled_campaigns": False}), ("--lite", {})]
    assert not calls["extract"][0][1].exists()   # the base-only directory is removed


def test_base_only_install_fails_on_a_tree_defect_before_any_smoke(tmp_path, monkeypatch):
    calls, args = _base_only_world(tmp_path, monkeypatch, tree_failures=["required file missing: mc2.exe"])
    with pytest.raises(SystemExit):
        release.check_base_only(tmp_path, [("mc2-base-pt1.zip", True, "mc2-base-pt1")], tmp_path, args)
    assert calls["smoke"] == []


def _promote(tmp_path, final_files, cut_files):
    import subprocess
    script = (release.REPO_ROOT / "scripts/build_release.sh").read_text(encoding="utf-8")
    function = script[script.index("promote_release_set() {"):].split("\n}\n", 1)[0] + "\n}\n"
    final, cut = tmp_path / "release_assets", tmp_path / "release_assets.cut"
    for directory, names in ((final, final_files), (cut, cut_files)):
        for name in names:
            (directory / name).parent.mkdir(parents=True, exist_ok=True)
            (directory / name).write_text(f"{directory.name}:{name}")
    from tools.lane_merge import git_bash   # a bare "bash" from a Python child is the WSL launcher, not Git Bash
    program = "set -euo pipefail\n" + function + '\npromote_release_set "$1" "$2"'
    subprocess.run([git_bash(), "-c", program,
                    "bash", cut.as_posix(), final.as_posix()], check=True,
                   **release.console_child.child_kwargs(redirected=True))
    return final, cut


def test_build_release_cuts_into_a_fresh_dir_and_promotes_after_the_last_guard():
    script = (release.REPO_ROOT / "scripts/build_release.sh").read_text(encoding="utf-8")
    assert script.index('OUTDIR="$CUT_DIR"') < script.index("release_packer.py\" base")
    guard = script.index("release_asset_guard.py\" \"$archive\"")
    docs_check = script.index("check_release_docs.py\" --zip-dir")
    assert guard < script.index("release_packer.py\" sums") < docs_check
    assert docs_check < script.index("    archive_symbols(engine") < script.index("promote_release_set \"$CUT_DIR\"")
    assert "promote_release_set \"$CUT_DIR\" \"$FINAL_OUTDIR\"" in script
    windows_trap = script.rsplit("trap ", 1)[1].split("\n", 1)[0]   # the last trap: the macOS branch above has its own
    assert "$CUT_DIR" in windows_trap
    assert "$OUTDIR\"" not in windows_trap   # the trap never removes the promoted set


def test_promotion_replaces_the_old_set_and_drops_stale_zips(tmp_path):
    final, cut = _promote(tmp_path, ["mc2-base-pt3.zip", "mc2-base-pt1.zip", "import-logs/old.txt",
                                     "release_install_report.json"],
                          ["mc2-base-pt1.zip", "mc2-base-pt2.zip", "import-logs/new.txt"])
    assert sorted(p.relative_to(final).as_posix() for p in final.rglob("*") if p.is_file()) == [
        "import-logs/new.txt", "mc2-base-pt1.zip", "mc2-base-pt2.zip"]
    assert (final / "mc2-base-pt1.zip").read_text() == "release_assets.cut:mc2-base-pt1.zip"
    assert not cut.exists()
