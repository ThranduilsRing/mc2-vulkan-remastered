"""ast.walk() for the checks that read every python file of the repo: the same order, as a list, in less time.

ast.walk() looks at every field of every node, names and line numbers included. Here a table made once per node class says which
fields can hold nodes at all (a Constant has none). Left out are the MARKS: Load/Store/Del and the operators, objects that
python shares between all nodes and that have no line, a third of what ast.walk() gives.
scripts/tests/test_ast_walk.py compares the two on the repo's own files.
"""
from __future__ import annotations

import ast

_AST = ast.AST
_NONE = type(None)
MARKS = (ast.expr_context, ast.boolop, ast.operator, ast.unaryop, ast.cmpop)


def _holds_nodes(kind) -> bool:
    """Can a field declared as `kind` (python 3.13: X, X | None, list[X]) hold a node? Unknown = yes."""
    if kind in (str, int, object, _NONE, *MARKS):       # identifier, int, constant value
        return False
    args = [a for a in getattr(kind, "__args__", ()) if a is not _NONE]
    return not args or any(_holds_nodes(a) for a in args)


class _Fields(dict):
    """{node class: its fields that can hold nodes other than MARKS, in the order of ast.iter_fields}"""

    def __missing__(self, kind):
        types = getattr(kind, "_field_types", {})
        names = self[kind] = tuple(f for f in kind._fields if f not in ("ctx", "op", "ops") and (f not in types or _holds_nodes(types[f])))
        return names


NODE_FIELDS = _Fields()


def walk(node: ast.AST) -> list[ast.AST]:
    out = [node]
    push = out.append
    fields = NODE_FIELDS
    for node in out:            # `out` grows while it is read: breadth first
        for name in fields[type(node)]:
            value = getattr(node, name, None)
            if value.__class__ is list:
                for item in value:
                    if isinstance(item, _AST):
                        push(item)
            elif isinstance(value, _AST):
                push(value)
    return out


def walk_scoped(tree: ast.AST, opens) -> tuple[list[ast.AST], list[ast.AST]]:
    """(the nodes as walk() gives them, for each the innermost node of a class in `opens` around it; `tree` itself for the outermost)."""
    out, scopes = [tree], [tree]
    fields = NODE_FIELDS
    for node, scope in zip(out, scopes):
        if type(node) in opens:
            scope = node
        for name in fields[type(node)]:
            value = getattr(node, name, None)
            if value.__class__ is list:
                for item in value:
                    if isinstance(item, _AST):
                        scopes.append(scope)
                        out.append(item)
            elif isinstance(value, _AST):
                scopes.append(scope)
                out.append(value)
    return out, scopes
