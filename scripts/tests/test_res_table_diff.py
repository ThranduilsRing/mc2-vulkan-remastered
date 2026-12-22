import importlib.util
from pathlib import Path


SCRIPT = Path(__file__).resolve().parents[2] / 'tools' / 'provenance' / 'res_table_diff.py'
SPEC = importlib.util.spec_from_file_location('res_table_diff', SCRIPT)
res_table_diff = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(res_table_diff)

PAIRS = ['resource.h:resource.h', 'strings.res.h:strings.res.h', 'strings.res.cpp:strings.res.cpp']


def _git(*args):
    return res_table_diff.git(*args).strip()   # console_child-wrapped: no console window


def _commit(message):
    _git('add', '--all')
    _git('commit', '-qm', message)
    return _git('rev-parse', 'HEAD')


def _base(tmp_path, monkeypatch):
    monkeypatch.chdir(tmp_path)
    _git('init', '-q')
    _git('config', 'user.name', 'Fixture author')
    _git('config', 'user.email', 'fixture@example.test')
    Path('resource.h').write_text('#define IDS_MOVED   30192\n#define ID_UNUSED   40002\n#define IDS_USED    45104\n')
    Path('strings.res.h').write_text('enum {\n\tIDS_KEPT\t = 0x10,\n};\n')
    # Raw cp1252 byte 0x92 and a \n escape: the tip spells the same bytes as \x92 and \012.
    Path('strings.res.cpp').write_bytes(b'{ IDS_KEPT, "Kerensky\x92s legacy\\nline two" },\n')
    Path('code.cpp').write_text('int a = IDS_USED + IDS_MOVED;\n')
    return _commit('base tables')


def test_moved_names_and_respelled_escapes_are_equivalent(tmp_path, monkeypatch, capsys):
    base = _base(tmp_path, monkeypatch)
    Path('resource.h').write_text('#define IDS_USED 45104\n')
    Path('strings.res.h').write_text('enum {\n    IDS_KEPT = 16,\n    IDS_MOVED = 30192,\n};\n')   # hex -> decimal, moved name
    Path('strings.res.cpp').write_bytes(b'    { IDS_KEPT, "Kerensky\\x92s legacy\\012line two" },\n')
    tip = _commit('regenerated tables')
    rows = res_table_diff.compare(base, tip, PAIRS)
    assert rows == [('MOVED', 'IDS_MOVED', 'resource.h', 'strings.res.h'), ('DROPPED', 'ID_UNUSED', '40002', '')]
    assert res_table_diff.main([base, tip, *[a for p in PAIRS for a in ('--pair', p)]]) == 0
    assert 'CHANGED 0, DROPPED-USED 0, DROPPED 1, MOVED 1, ADDED 0' in capsys.readouterr().err


def test_changed_value_text_and_used_drop_fail(tmp_path, monkeypatch, capsys):
    base = _base(tmp_path, monkeypatch)
    Path('resource.h').write_text('#define IDS_MOVED 30193\n#define IDS_NEW 7\n')            # value changed, IDS_USED dropped
    Path('strings.res.cpp').write_bytes(b'{ IDS_KEPT, "Kerensky\'s legacy\\nline two" },\n')   # 0x92 became an ASCII quote
    tip = _commit('bad regeneration')
    rows = res_table_diff.compare(base, tip, PAIRS)
    kinds = {(kind, name) for kind, name, *_ in rows}
    assert kinds == {('CHANGED', 'IDS_MOVED'), ('CHANGED', 'IDS_KEPT (text)'), ('DROPPED', 'ID_UNUSED'),
                     ('DROPPED-USED', 'IDS_USED'), ('ADDED', 'IDS_NEW')}
    assert [r[3] for r in rows if r[0] == 'DROPPED-USED'] == ['code.cpp']
    assert res_table_diff.main([base, tip, *[a for p in PAIRS for a in ('--pair', p)]]) == 1
    capsys.readouterr()


def test_c_text_decodes_escapes():
    assert res_table_diff.c_text(r'"a\nb\012c\x41\\\"\?"') == 'a\nb\nc' + 'A' + '\\"?'
