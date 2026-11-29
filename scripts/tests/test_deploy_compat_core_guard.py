"""deploy_payload.compat_core_items: a deploy only ADDS new mods/<pack> folders; an existing pack in the target (the owner's) is never written."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import deploy_payload as dp  # noqa: E402


def _built(tmp_path):
    out = tmp_path / "build"
    for mod in ("compat-core", "mc2x-compat", "mco-compat"):
        (out / mod / "data").mkdir(parents=True)
        (out / mod / "data" / f"{mod}.txt").write_text("split")
        (out / mod / "mod.json").write_text("{}")
    (out / "compat-core" / "compat_core_report.json").write_text("{}")
    return out


def test_new_target_gets_all_three_packs(tmp_path):
    items = dp.compat_core_items(_built(tmp_path), tmp_path / "install")
    assert sorted({rel.split("/")[1] for _sp, rel, _k in items}) == ["compat-core", "mc2x-compat", "mco-compat"]
    assert not any(rel.endswith("compat_core_report.json") for _sp, rel, _k in items)


def test_existing_unsplit_packs_are_never_in_the_payload(tmp_path):
    target = tmp_path / "install"
    for pack in ("mc2x-compat", "mco-compat"):
        (target / "mods" / pack / "data").mkdir(parents=True)
        (target / "mods" / pack / "mod.json").write_text('{"id": "full"}')
    items = dp.compat_core_items(_built(tmp_path), target)
    assert {rel.split("/")[1] for _sp, rel, _k in items} == {"compat-core"}
    assert all(rel.startswith("mods/compat-core/") for _sp, rel, _k in items)


def test_existing_compat_core_and_packs_leave_nothing_to_ship(tmp_path):
    target = tmp_path / "install"
    for pack in ("compat-core", "mc2x-compat", "mco-compat"):
        (target / "mods" / pack).mkdir(parents=True)
    assert dp.compat_core_items(_built(tmp_path), target) == []
