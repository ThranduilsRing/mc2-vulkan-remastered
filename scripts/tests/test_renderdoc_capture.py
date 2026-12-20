import argparse
import sys
from pathlib import Path
from unittest.mock import Mock

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import renderdoc_capture as capture


@pytest.mark.parametrize("equivalent", [False, True])
def test_xml_baseline_alias_rejected(tmp_path, monkeypatch, equivalent):
    baseline = tmp_path / "baseline.xml"
    baseline.write_text("original")
    xml = tmp_path / "sub" / ".." / "baseline.xml" if equivalent else baseline
    (tmp_path / "sub").mkdir()
    monkeypatch.setattr(capture, "run_capture", Mock(return_value=tmp_path / "new.rdc"))
    monkeypatch.setattr(capture, "find_renderdoccmd", Mock(return_value=Path("rdoc")))
    convert = Mock()
    monkeypatch.setattr(capture, "convert_capture", convert)
    args = argparse.Namespace(skip_convert=False, xml=str(xml), baseline=str(baseline), renderdoccmd=None)
    with pytest.raises(SystemExit, match="baseline"):
        capture.cmd_capture(args)
    convert.assert_not_called()
    assert baseline.read_text() == "original"


@pytest.mark.parametrize("returncode", [0, 1, 4])
def test_stale_capture_rejected(tmp_path, monkeypatch, returncode):
    exe = tmp_path / "mc2.exe"
    exe.touch()
    out = tmp_path / "old.rdc"
    out.write_bytes(b"stale")
    monkeypatch.setattr(capture, "_disk_guard_advisory", Mock())
    monkeypatch.setattr(capture, "find_renderdoccmd", Mock(return_value=Path("rdoc")))
    monkeypatch.setattr(capture.nofocus, "run", Mock(return_value=argparse.Namespace(returncode=returncode)))
    args = argparse.Namespace(out=str(out), mission="mc2_01", frame=120, exe=str(exe), renderdoccmd=None)
    with pytest.raises(SystemExit):
        capture.run_capture(args)
