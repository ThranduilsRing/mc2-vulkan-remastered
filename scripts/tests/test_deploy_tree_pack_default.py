"""The cooked tree pack ships by default when its folder exists; MC2_TREE_MAKER_PACK overrides it."""
import deploy_payload as dp


def _fake(tmp_path, monkeypatch, with_pack=True, with_mapping=True):
    pack = tmp_path / "pack"
    pack.mkdir()
    if with_pack:
        (pack / "manifest.json").write_text("{}")
    src = tmp_path / "src"
    (src / "data/tree_maker").mkdir(parents=True)
    if with_mapping:
        (src / "data/tree_maker/mapping.json").write_text("{}")
    monkeypatch.setattr(dp, "DEFAULT_TREE_MAKER_PACK", str(pack))
    monkeypatch.delenv("MC2_TREE_MAKER_PACK", raising=False)
    return src, pack


def test_default_pack_ships_when_present(tmp_path, monkeypatch):
    src, pack = _fake(tmp_path, monkeypatch)
    assert dp.tree_maker_pack_dir(str(src)) == str(pack)


def test_no_default_without_pack_or_mapping(tmp_path, monkeypatch):
    src, _ = _fake(tmp_path, monkeypatch, with_pack=False)
    assert dp.tree_maker_pack_dir(str(src)) == ""
    src, _ = _fake(tmp_path / "b", monkeypatch, with_mapping=False) if (tmp_path / "b").mkdir() is None else (None, None)
    assert dp.tree_maker_pack_dir(str(src)) == ""


def test_env_overrides_and_can_disable(tmp_path, monkeypatch):
    src, _ = _fake(tmp_path, monkeypatch)
    monkeypatch.setenv("MC2_TREE_MAKER_PACK", "X:/other")
    assert dp.tree_maker_pack_dir(str(src)) == "X:/other"
    monkeypatch.setenv("MC2_TREE_MAKER_PACK", "off")
    assert dp.tree_maker_pack_dir(str(src)) == ""
