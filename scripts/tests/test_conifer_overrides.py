"""Pin the tree models available through the Updated Trees graphics option."""
import hashlib
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
REGISTRY = ROOT / 'data/model_overrides/models.json'
PINS = ROOT / 'scripts/intentional-asset-changes.json'


def test_updated_trees_include_the_owner_build_replacements():
    entries = json.loads(REGISTRY.read_bytes())['overrides']
    assert {entry['replaces'] for entry in entries if entry['replaces'].startswith('tree:')} == {
        'tree:tc1_1', 'tree:tc1_2', 'tree:tc1_3', 'tree:tc1_4',
        'tree:pine1', 'tree:pine2', 'tree:pine3',
    }


def test_deploy_preserves_the_override_registry():
    expected = json.loads(PINS.read_bytes())['data/model_overrides/models.json']
    assert expected == hashlib.sha256(REGISTRY.read_bytes()).hexdigest()
