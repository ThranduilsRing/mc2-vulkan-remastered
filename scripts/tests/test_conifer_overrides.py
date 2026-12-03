"""Keep stock trees out of the bundled render override registry."""
import hashlib
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
REGISTRY = ROOT / 'data/model_overrides/models.json'
PINS = ROOT / 'intentional-asset-changes.json'


def test_stock_trees_use_stock_models():
    entries = json.loads(REGISTRY.read_bytes())['overrides']
    assert not any(entry['replaces'].casefold().startswith('tree:') for entry in entries)


def test_deploy_preserves_the_override_registry():
    expected = json.loads(PINS.read_bytes())['data/model_overrides/models.json']
    assert expected == hashlib.sha256(REGISTRY.read_bytes()).hexdigest()
