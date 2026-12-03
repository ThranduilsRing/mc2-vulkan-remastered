"""Local parts/signature proof; all private keys are ephemeral test keys."""
import csv
import hashlib
import json
from pathlib import Path
import sys
import zipfile

import pytest
from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import make_release_manifest as release


def test_parts_signature_reassembly_and_tampering(tmp_path):
    source = tmp_path / 'data/missions/mc2_01.r32'
    source.parent.mkdir(parents=True)
    source.write_bytes(bytes(range(256)))
    second = tmp_path / 'second.csv'
    second.write_bytes(b'other file')
    key = Ed25519PrivateKey.generate()
    out = tmp_path / 'parts'
    manifest = release.build([('data/missions/mc2_01.r32', source), ('data/tuning.csv', second)],
                             out, 'test', 'a' * 40, key, part_bytes=37)
    row = manifest['files'][0]
    assert len(row['parts']) == 7
    assert max(p['bytes'] for p in row['parts']) <= 37
    assert b''.join((out / p['name']).read_bytes()[p['part_offset']:p['part_offset'] + p['bytes']]
                    for p in row['parts']) == source.read_bytes()
    assert manifest['files'][1]['parts'][0]['part_offset'] == 34
    assert len(manifest['parts']) == 8
    assert all(p['bytes'] <= 37 for p in manifest['parts'])
    assert row['sha256'] == hashlib.sha256(source.read_bytes()).hexdigest()
    assert manifest['loose_classes']['missions and beauty sidecars']['bytes'] == 256
    assert '256 bytes' in (out / 'release-notes.txt').read_text()
    with pytest.raises(InvalidSignature):
        release.verify(out, Ed25519PrivateKey.generate().public_key())
    (out / row['parts'][0]['name']).write_bytes(b'x' * 37)
    with pytest.raises(ValueError, match='part sha256'):
        release.verify(out, key.public_key())
    (out / 'manifest.json').write_bytes(b'{}')
    with pytest.raises(InvalidSignature):
        release.verify(out, key.public_key())


@pytest.mark.parametrize('name,content', [('data/tgl/mw5/bad.glb', b'bad'),
                                       ('renamed.glb', b'UnityFS bad'), ('inner.zip', b'PK\x03\x04bad')])
def test_denied_members_inside_pack_fail_before_output(tmp_path, name, content):
    pack = tmp_path / 'loose.mc2pak'
    with zipfile.ZipFile(pack, 'w') as archive:
        archive.writestr(name, content)
    with pytest.raises(ValueError):
        release.build([('paks/loose.mc2pak', pack)], tmp_path / 'out', 'test', 'abc', Ed25519PrivateKey.generate())
    assert not (tmp_path / 'out').exists()


def test_selection_keeps_native_data_and_only_campaign_dependencies(tmp_path, monkeypatch):
    monkeypatch.setattr(release, 'CAMPAIGNS', ('campaign',))
    permission = tmp_path / 'permissions.json'
    permission.write_text(json.dumps({'campaign': {'bundle': True, 'credits_file': 'art.fst'}}))
    monkeypatch.setattr(release.package, 'PERMISSIONS', permission)
    monkeypatch.setattr(release.package, 'verified_credits', lambda *args: [])
    files = {'mods/campaign/mod.json': json.dumps({'id': 'campaign', 'dependencies': ['compat-core']}),
             'mods/compat-core/mod.json': json.dumps({'id': 'compat-core'}),
             'mods/unrelated/mod.json': '{}', 'data/missions/a.png': 'beauty',
             'data/tgl/a.png': 'packed', 'data/tuning.csv': 'tuning',
             'cache/a.bin': 'cache', 'options.cfg': 'player', 'harness_a_stdout.txt': 'log',
             'mc2.pdb': 'symbols', 'data/savegame/a.fit': 'save', 'art.fst': 'stock'}
    for rel, content in files.items():
        path = tmp_path / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content)
    (tmp_path / 'paks').mkdir()
    with zipfile.ZipFile(tmp_path / 'paks/loose.mc2pak', 'w') as archive:
        archive.writestr('data/tgl/a.png', 'packed')
    with (tmp_path / '.deployed_manifest.csv').open('w', newline='') as stream:
        writer = csv.writer(stream)
        writer.writerow(['manifest_version', 'v1', '', '', '', '', ''])
        writer.writerow(['relpath', 'sha256'])
    selected, mods, notes, _ = release.selected_files(tmp_path)
    assert mods == ['campaign', 'compat-core']
    assert notes == []
    assert {rel for rel, _ in selected} == {'mods/campaign/mod.json', 'mods/compat-core/mod.json',
        'data/missions/a.png', 'data/tuning.csv', 'paks/loose.mc2pak', 'art.fst'}


    (tmp_path / 'mods/compat-core/mod.json').unlink()
    selected, mods, notes, _ = release.selected_files(tmp_path)
    assert mods == []
    assert notes == ['Omitted campaign; missing: compat-core']
    assert all(not rel.startswith('mods/') for rel, _ in selected)
