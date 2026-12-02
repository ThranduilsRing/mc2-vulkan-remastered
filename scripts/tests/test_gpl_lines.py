import csv
import importlib.util
import io
from pathlib import Path
import subprocess


SCRIPT = Path(__file__).resolve().parents[2] / 'tools' / 'provenance' / 'gpl_lines.py'
SPEC = importlib.util.spec_from_file_location('gpl_lines', SCRIPT)
gpl_lines = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(gpl_lines)


def test_attribution_across_rename_and_copy(tmp_path, monkeypatch, capsys):
    monkeypatch.chdir(tmp_path)

    def git(*args):
        return subprocess.check_output(['git', *args]).decode().strip()

    def commit(message):
        git('add', '--all')
        git('commit', '-qm', message)
        return git('rev-parse', 'HEAD')

    git('init', '-q')
    git('config', 'user.name', 'Same author for all histories')
    git('config', 'user.email', 'fixture@example.test')
    original = 'Microsoft original contribution to this fixture\n'
    port = 'Long upstream addition to the existing source survives into copies\n'
    Path('original.txt').write_text(original)
    monkeypatch.setattr(gpl_lines, 'MICROSOFT', commit('Original import'))
    Path('original.txt').write_text(original + port)
    monkeypatch.setattr(gpl_lines, 'FORK', commit('Fork contribution'))
    git('mv', 'original.txt', 'renamed, file.txt')
    commit('Rename downstream')
    Path('copied.txt').write_text(port + 'Downstream contribution\n')
    Path('renamed, file.txt').write_text(original + port + 'Another downstream line\n')
    Path('binary.dat').write_bytes(b'\0Binary\n')
    commit('Copy downstream')
    Path('copied.txt').write_text('Uncommitted edit\n')

    assert gpl_lines.main(['--check']) == 1
    assert list(csv.reader(io.StringIO(capsys.readouterr().out))) == [
        ['file', 'alariq_lines'], ['copied.txt', '1'],
        ['renamed, file.txt', '1'], ['TOTAL', '2'],
    ]
    Path('renamed, file.txt').write_text(original)
    git('rm', '-f', 'copied.txt')
    commit('Remove fork contributions')
    assert gpl_lines.main(['--check']) == 0
    assert capsys.readouterr().out == 'file,alariq_lines\nTOTAL,0\n'

    Path('restored.txt').write_text(port)
    monkeypatch.setattr(gpl_lines, 'FORK', commit('Add another upstream file'))
    monkeypatch.setattr(gpl_lines, 'BEFORE_DELETE', git('rev-parse', 'HEAD'))
    git('rm', 'restored.txt')
    commit('Delete file')
    Path('restored.txt').write_text(port)
    monkeypatch.setattr(gpl_lines, 'RESTORE', commit('Restore exact file').encode())
    git('mv', 'restored.txt', 'restored-renamed.txt')
    commit('Rename restored file')
    assert gpl_lines.main(['--check']) == 1
    assert capsys.readouterr().out == 'file,alariq_lines\nrestored-renamed.txt,1\nTOTAL,1\n'
