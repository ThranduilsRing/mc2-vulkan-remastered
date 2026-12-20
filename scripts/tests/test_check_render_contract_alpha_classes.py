import importlib.util
from pathlib import Path
from unittest.mock import patch

import pytest

PATH = Path(__file__).resolve().parents[1] / 'check-render-contract-alpha-classes.py'
spec = importlib.util.spec_from_file_location('alpha_classes', PATH)
checker = importlib.util.module_from_spec(spec)
spec.loader.exec_module(checker)
VK_READER = 'shaders/vulkan/screen_shadow_csm.frag.slang'


def test_block_comment_unemitted_class():
    original = checker.read
    def read(rel):
        text = original(rel)
        return text + '\n/* Alpha-test props emit 0.3125. */\n' if rel == checker.VK_PROP else text
    with patch.object(checker, 'read', side_effect=read):
        assert checker.run() == 1


def test_comment_lines_and_code_separation():
    code, comments = checker.split_comments('float x; /* first\n Alpha 0.3125. */ float y; // last\n')
    assert comments == [(1, 'first'), (2, 'Alpha 0.3125.'), (2, 'last')]
    assert '0.3125' not in code
    assert code.count('\n') == 2
    assert 'float y;' in code


@pytest.mark.parametrize('predicate', ['gbuf1.a>0.3 && gbuf1.a<=0.5', 'gbuf1.a>0.1 || gbuf1.a<=0.5'])
def test_vulkan_reader_drift(predicate):
    original = checker.read
    def read(rel):
        text = original(rel)
        return text.replace('gbuf1.a>0.1 && gbuf1.a<=0.5', predicate) if rel == VK_READER else text
    with patch.object(checker, 'read', side_effect=read):
        try:
            result = checker.run()
        except SystemExit as exc:
            result = exc.code
        assert result in (1, 2)


def test_live_contract():
    assert checker.run() == 0
