"""tools/toy_scene/fx_ages.py: a missing sequence log is missing evidence, never a verified no-fire run."""
import importlib.util
import json
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]


def _load(name):
    spec = importlib.util.spec_from_file_location(name, ROOT / f"tools/toy_scene/{name}.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


fx_ages = _load("fx_ages")
fpj = _load("fx_parity_jobs")


def test_volleys_of_a_dir_without_a_log_is_an_error(tmp_path):
    with pytest.raises(fx_ages.MissingSequenceLog):
        fx_ages.volleys(tmp_path)


def test_volleys_of_an_empty_log_is_a_verified_no_fire(tmp_path):
    (tmp_path / "run_sequence.log").write_text("")
    assert fx_ages.volleys(tmp_path) == []
    (tmp_path / "run_sequence.log").write_text("[FX_FORCE_SPAWN loop] event=mech_fire slot=0 scenarioTime=1.5\n")
    assert fx_ages.volleys(tmp_path) == [1.5]


def test_isolation_rejects_a_background_arm_with_no_sequence_log(tmp_path):
    game, bg = tmp_path / "game", tmp_path / "bg"
    game.mkdir(); bg.mkdir()
    (game / "run_sequence.log").write_text("[FX_FORCE_SPAWN loop] event=mech_fire slot=0 scenarioTime=5.0\n")
    (game / "seq_0007.json").write_text(json.dumps({"sim_identity": {"scenario_time": 5.297}}))
    (bg / "seq_0003.json").write_text(json.dumps({"sim_identity": {"scenario_time": 5.3}}))   # same time, but no log: it may have fired
    row = {"game": "seq_0007.png", "age": 0.297}
    bad = fpj.check_isolation(game, row, [str(bg / "seq_0003.png")])
    assert "NO SEQUENCE LOG" in bad
