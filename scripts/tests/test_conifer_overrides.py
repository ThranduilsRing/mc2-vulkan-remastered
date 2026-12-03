"""Keep stock pines out of the bundled render override registry."""
import hashlib
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
REGISTRY = ROOT / 'data/model_overrides/models.json'
PINS = ROOT / 'intentional-asset-changes.json'


def test_stock_pines_use_stock_models():
    keys = {entry['replaces'] for entry in json.loads(REGISTRY.read_bytes())['overrides']}
    for n in (1, 2, 3):
        assert f'tree:pine{n}' not in keys
        assert f'tree:pine{n}dead' not in keys
    assert {f'tree:tc1_{n}' for n in (1, 2, 3, 4)} <= keys


def test_deploy_preserves_the_override_registry():
    expected = json.loads(PINS.read_bytes())['data/model_overrides/models.json']
    assert expected == hashlib.sha256(REGISTRY.read_bytes()).hexdigest()
