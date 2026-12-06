"""pe_icon reads RT_GROUP_ICON sizes from a real PE (3 KB resource-only DLL built from a 16 + 256 px .ico)."""
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import pe_icon

FIXTURE = Path(__file__).parent / "fixtures" / "icon_16_256.dll"
REPO = Path(__file__).resolve().parents[2]


def test_icon_sizes_from_real_pe():
    assert pe_icon.icon_sizes(FIXTURE) == [16, 256]
    assert pe_icon.main([str(FIXTURE)]) == 0
    assert pe_icon.main([str(FIXTURE), "--require", "16,48"]) == 1


def test_pe_without_icon_is_reported_empty(tmp_path):
    exe = tmp_path / "plain.exe"
    data = bytearray(FIXTURE.read_bytes())
    # zero the resource data directory entry: same PE, no resources
    import struct
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    struct.pack_into("<II", data, pe + 24 + 112 + 16, 0, 0)
    exe.write_bytes(bytes(data))
    assert pe_icon.icon_sizes(exe) == []
    assert pe_icon.main([str(exe)]) == 1


def test_release_verify_tree_rejects_exe_without_icon(tmp_path):
    import test_release_zip_install as release
    shutil.copy(FIXTURE, tmp_path / "mc2.exe")
    assert release.verify_exe_icons(tmp_path) == []  # fixture has 16 + 256
    (tmp_path / "mc2.exe").write_bytes(b"MZ" + b"\0" * 100)
    assert release.verify_exe_icons(tmp_path)
