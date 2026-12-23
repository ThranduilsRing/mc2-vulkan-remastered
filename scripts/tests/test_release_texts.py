"""The public texts beside the release say what the release is (lane 1008): the program to start, the open reports, the install rules,
the runbook the maintainer cuts with, the notices of copied shader code, and no private host values in the public scripts."""
from __future__ import annotations

import re
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "tools" / "farm"))
sys.path.insert(0, str(ROOT / "tools" / "ops"))

import release_update  # noqa: E402

RUNBOOKS = ("docs/RELEASE-PROCESS.md", "docs/release-checklist.md")
HOST_SCRIPTS = ("scripts/console_child.py", "tools/farm/mac_perf.py", "tools/ops/farm_feeder.py")
# Closed on GitHub by 2026-12-22 (gh issue list); an issue table that shows one of them as open misleads a player.
CLOSED = (8, 9, 24, 34, 35, 42, 43, 45, 49)


def text(name: str) -> str:
    return (ROOT / name).read_text(encoding="utf-8")


def test_readme_names_the_shipped_program_repository_and_defaults():
    readme = text("README.md")
    assert "mc2-launcher" not in readme and "mc2-opengl-remastered" not in readme
    assert "/mc2-vulkan-remastered/releases/latest)**: a self-contained install. Run `mc2.exe`." in readme
    assert "compiled out in the default build" not in readme and "multiplayer currently compiled out" not in readme
    remastered_default = re.search(r"bool remasteredBuildings = (true|false);", text("Gates/render_options.h")).group(1)
    assert ("Classic building art by default" in readme) == (remastered_default == "false")
    assert "About 6 GB of disk space" not in readme


def test_release_readme_lists_no_closed_report_and_says_how_to_make_the_log():
    readme = text("release/RELEASE_README.md")
    listed = {int(n) for n in re.findall(r"^\| \[#(\d+)\]", readme, re.M)}
    assert listed and not listed & set(CLOSED)
    trouble = readme[readme.index("## Troubleshooting"):]
    assert trouble.index("MC2_LOG=1") < trouble.index("stderr.log")
    assert len(release_update.README_SPAN.findall(readme)) == 1
    assert "both campaign archives or neither" in readme.lower()


def test_install_txt_is_ascii_keeps_its_span_and_names_both_campaign_rules():
    raw = (ROOT / "release/INSTALL.txt").read_bytes()
    install = raw.decode("ascii")
    assert len(release_update.INSTALL_SPAN.findall(install)) == 1
    flat = " ".join(install.split())
    assert "both campaign zips or none" in flat
    assert "copy your own campaigns from the old mods folder" in flat


def test_the_update_guides_keep_the_campaign_rules():
    """release_update.py swaps the download step for the update's; the campaign rules must stand outside that span."""
    guides = release_update.render_guides(ROOT, "9.9.9", "mc2-update-9.9.9.zip", 1_000_000,
                                          "https://example.invalid/base", "0.1.4")
    install = " ".join(guides["INSTALL.txt"].decode("ascii").split())
    assert "both campaign zips or none" in install
    assert "copy your own campaigns from the old mods folder" in install
    assert "both campaign archives or neither" in guides["RELEASE_README.md"].decode("utf-8").lower()


@pytest.mark.parametrize("name", RUNBOOKS)
def test_runbooks_name_only_drives_tags_and_tools_that_exist(name):
    doc = text(name)
    assert not re.search(r"\bG:[/\\]", doc)
    assert "tag v<version>" not in doc and "two manifest files" not in doc and "ALONGSIDE" not in doc
    for tool in sorted(set(re.findall(r"\b((?:scripts|tools)/[\w/.-]+\.(?:py|sh))\b", doc))):
        assert (ROOT / tool).is_file(), f"{name} names {tool}, which is not in the tree"


def test_runbook_cuts_the_update_and_uploads_only_zips_and_sums_after_the_go():
    doc = text("docs/RELEASE-PROCESS.md")
    section = doc[doc.index("## Current Windows update release"):]
    for need in ("release_update.py build", "release_update.py verify", "--base-version", "--installed-update",
                 "test_release_zip_install.py", "MC2_COMPILE_CACHE=0 MC2_NINJA_TREE=build64-release", "SHA256SUMS.txt"):
        assert need in section, need
    assert "only after the owner's go" in section and "nothing else" in section


MKDIR_LINE = "mkdir -p $W/prior-014 $W/prior-base $W/paks $W/engine $W/tmp $EVID   # deploy_payload.py needs $W/engine to exist"
DEPLOY_START = "py -3 scripts/deploy_payload.py $W/engine "


def test_runbook_makes_the_deploy_folders_on_one_line_before_the_deploy_line():
    """A pin on two lines of the recipe, not a proof of it (the recipe is proven when the release is cut):
    deploy_payload.py refuses a target that does not exist. Whoever changes either line changes this test too."""
    doc = text("docs/RELEASE-PROCESS.md")
    lines = [line.strip() for line in doc[doc.index("## Current Windows update release"):].splitlines()]
    assert lines.count(MKDIR_LINE) == 1
    deploys = [i for i, line in enumerate(lines) if line.startswith(DEPLOY_START)]
    assert deploys and lines.index(MKDIR_LINE) < deploys[0]


def test_notices_carry_the_hex_tiling_and_ashima_licences_for_files_that_exist():
    notices = text("release/notices/THIRD_PARTY_NOTICES.md")
    for heading, copyright in (("## Morten S. Mikkelsen hex tiling", "Copyright (c) 2022 mmikk"),
                               ("## Ashima Arts simplex noise", "Copyright (C) 2011 by Ashima Arts (Simplex noise)")):
        block = notices[notices.index(heading):]
        block = block[:block.index("```\n", block.index("```text") + 7)]
        assert copyright in block and "Permission is hereby granted, free of charge" in block
        used = block[block.index("Used in"):block.index("Original licence")]
        paths = re.findall(r"`([^`]+)`", used)
        assert paths and all((ROOT / p).is_file() for p in paths), paths
    credits = text("release/notices/CREDITS.txt")
    assert "data/defs/ui/canon_variants.txt" in credits and (ROOT / "data/defs/ui/canon_variants.txt").is_file()


@pytest.mark.parametrize("name", HOST_SCRIPTS)
def test_public_scripts_hold_no_private_address_or_user_folder(name):
    source = text(name)
    assert not re.search(r"192\.168\.|\b100\.\d+\.\d+\.\d+|Users[\\/]+[A-Za-z]", source)


def test_farm_feeder_without_the_mac_address_says_what_to_set(monkeypatch):
    import farm_feeder
    monkeypatch.delenv("MC2_FARM_MAC", raising=False)
    with pytest.raises(farm_feeder.FarmRefused, match="Set MC2_FARM_MAC"):
        farm_feeder.host_addr("mac")
    monkeypatch.setenv("MC2_FARM_MAC", "player@mac.example")
    assert farm_feeder.host_addr("mac") == "player@mac.example"


def test_mac_perf_without_the_mac_address_says_what_to_set(monkeypatch, capsys):
    import mac_perf
    monkeypatch.setattr(mac_perf, "HOST", "")
    monkeypatch.setattr(mac_perf, "cmd_measure", lambda a: pytest.fail("measured without a host"))
    with pytest.raises(SystemExit) as stop:
        mac_perf.main(["measure", "a" * 40])
    assert stop.value.code == 2 and "Set MC2_FARM_MAC" in capsys.readouterr().err
