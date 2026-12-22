"""INSTALL.txt generator: disk-space figures come from the real zips, the text is plain ASCII, and the order/wording fixes stay."""
import pathlib
import re
import sys
import zipfile

import pytest

REPO = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "scripts"))
import check_release_docs  # noqa: E402
import test_release_zip_install as rz  # noqa: E402


def make_set(tmp, base_mb=3, camp_mb=5):
    def zip_of(name, members):
        with zipfile.ZipFile(tmp / name, "w", zipfile.ZIP_STORED) as z:
            for member, size in members:
                z.writestr(member, b"\0" * size)
    zip_of("mc2-base-pt1.zip", [("mc2.exe", base_mb * 1_000_000), ("license.txt", 10)])
    zip_of("mc2-campaigns-pt1.zip", [("mods/c/data.bin", camp_mb * 1_000_000), ("license.txt", 10)])
    return tmp


def render(tmp, template=REPO / "release" / "INSTALL.txt"):
    out = tmp / "out.txt"
    rz.write_install_guide(tmp, template, out)
    return out.read_text(encoding="utf-8")


def test_template_renders_ascii_with_real_figures(tmp_path):
    text = render(make_set(tmp_path))
    assert text.isascii() and not re.search(r"@[A-Z_]+@", text)
    m = re.search(r"allow about (\d+) GB free.*?\(([\d.]+) GB of zips plus ([\d.]+) GB extracted\).*?needs about (\d+) GB \(([\d.]+) GB of zips plus ([\d.]+) GB extracted\)", text, re.S)
    assert m, text[:600]
    assert int(m.group(4)) >= 1 and int(m.group(4)) <= int(m.group(1))
    assert float(m.group(6)) <= float(m.group(3)) and float(m.group(5)) <= float(m.group(2))


def test_wording_fixes_are_present():
    t = (REPO / "release" / "INSTALL.txt").read_text(encoding="utf-8")
    assert t.index('Click "More info"') < t.index('Click "Run anyway"')
    assert "Do not start the game until every zip has finished extracting" in t
    assert "-Force" in t and "overwrite the licence files" in t
    assert "15 GB" not in t and "8.5 GB" not in t


def test_non_ascii_template_is_refused(tmp_path):
    make_set(tmp_path)
    bad = tmp_path / "INSTALL.txt"
    bad.write_text("A dash — here\n@ZIP_LIST@\n", encoding="utf-8")
    with pytest.raises(ValueError, match="plain ASCII"):
        rz.write_install_guide(tmp_path, bad, tmp_path / "out.txt")


def test_release_doc_check_flags_non_ascii_install_txt():
    files = {"mc2-base-pt1.zip": 1}
    ok = check_release_docs.check_doc("INSTALL.txt", "mc2-base-pt1.zip (0.0 MB)\n", files, must_list=False)
    bad = check_release_docs.check_doc("INSTALL.txt", "mc2-base-pt1.zip — x\n", files, must_list=False)
    other = check_release_docs.check_doc("RELEASE_README.md", "mc2-base-pt1.zip — x\n", files, must_list=False)
    assert not any("ASCII" in p for p in ok + other)
    assert any("not plain ASCII" in p for p in bad)
