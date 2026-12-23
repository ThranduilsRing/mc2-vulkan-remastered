"""scripts/ast_walk.py gives what ast.walk gives, without the marks, in the same order, on the repo's own files."""
import ast
import sys
import warnings
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import ast_walk  # noqa: E402

EVERY_FORM = """
@deco(1)
async def f[T: int](a: int = 1, /, *b, c=2, **d) -> int:
    global g
    async with x as y, z: pass
    async for i in j: yield
    else: await k
    return [p async for p in q if r]
class C[T](B, metaclass=M):
    x: int = 1
    def m(self): late = lambda v, *, w=1: (yield from v)
type A[*Ts, **P] = dict[str, P]
match s:
    case {"k": 1, **rest} | [1, *others] | C(a, b=2) | None as whole if t: del u[1:2:3], v
try: raise E from e
except* (E1, E2) as err: assert a, "m"
else: a, *b = 1 if not c else -d
finally: a += b @ c; e = a < b <= c != 1; f = {**a, 1: 2}; g = {1, 2}; h = {k: v for k, v in z}; i = f"{a!r:>{w}}"
while (n := 1) and x or y: break
import a.b as c
from .. import d as e, f
"""


def trees():
    if sys.version_info >= (3, 12):
        yield ast.parse(EVERY_FORM)
    with warnings.catch_warnings():
        warnings.simplefilter("ignore", SyntaxWarning)
        for path in sorted((ROOT / "scripts").glob("*.py")) + sorted((ROOT / "tools").glob("*.py")):
            yield ast.parse(path.read_text(encoding="utf-8-sig", errors="replace"))


def test_the_same_nodes_in_the_same_order():
    for tree in trees():
        expected = [n for n in ast.walk(tree) if not isinstance(n, ast_walk.MARKS)]
        assert list(map(id, ast_walk.walk(tree))) == list(map(id, expected))


def test_every_node_knows_the_scope_around_it():
    opens = (ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef, ast.Lambda)
    for tree in trees():
        expected = {}

        def visit(node, scope):
            expected[id(node)] = id(scope)
            for child in ast.iter_child_nodes(node):
                visit(child, node if isinstance(node, opens) else scope)

        visit(tree, tree)
        nodes, scopes = ast_walk.walk_scoped(tree, opens)
        assert [id(n) for n in nodes] == [id(n) for n in ast_walk.walk(tree)]
        assert all(expected[id(n)] == id(s) for n, s in zip(nodes, scopes))
