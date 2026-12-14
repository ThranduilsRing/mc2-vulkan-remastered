"""Lossless lexical helpers for ABL source text.

Token kinds produced by :func:`tokenize`:

* ``"ws"`` -- a run of whitespace;
* ``"ident"`` -- ``[A-Za-z_][A-Za-z0-9_]*``;
* ``"number"`` -- digits with an optional fractional part;
* ``"string"`` -- a double-quoted string (there are no escapes);
* ``"line_comment"`` -- ``//`` up to, but not including, the end of the line;
* ``"block_comment"`` -- ``/* ... */``;
* ``"directive"`` -- a ``#include`` / ``#include_`` line; and
* ``"punct"`` -- any other single character.

Tokenizing is lossless: joining the ``text`` of every token reproduces the
original source exactly, and token offsets are contiguous.
"""

from __future__ import annotations

from dataclasses import dataclass

from .errors import ConvertError


__all__ = [
    "Call",
    "Token",
    "find_calls",
    "includes",
    "module_header",
    "tokenize",
]


@dataclass(frozen=True)
class Token:
    """One lexical token. ``start`` is inclusive and ``end`` is exclusive."""

    kind: str
    text: str
    start: int
    end: int


@dataclass(frozen=True)
class Call:
    """A function-like call found in ABL source."""

    name: str
    name_start: int
    open_paren: int
    close_paren: int
    args: tuple[str, ...]


def _is_ident_start(ch: str) -> bool:
    return "A" <= ch <= "Z" or "a" <= ch <= "z" or ch == "_"


def _is_ident_part(ch: str) -> bool:
    return _is_ident_start(ch) or "0" <= ch <= "9"


def _is_digit(ch: str) -> bool:
    return "0" <= ch <= "9"


def _is_directive_start(src: str, pos: int) -> bool:
    """Return whether a ``#include`` directive starts at ``pos``.

    A directive is a line whose first non-blank text is ``#include_`` or
    ``#include``.  Only blanks may precede it on its line.
    """

    if not (src.startswith("#include_", pos) or src.startswith("#include", pos)):
        return False
    line_start = src.rfind("\n", 0, pos) + 1
    return src[line_start:pos].strip(" \t\r\f\v") == ""


def tokenize(src: str) -> list[Token]:
    """Split ``src`` into lossless ABL tokens."""

    tokens: list[Token] = []
    i = 0
    n = len(src)

    while i < n:
        start = i
        ch = src[i]

        if ch.isspace():
            i += 1
            while i < n and src[i].isspace():
                i += 1
            kind = "ws"
        elif ch == "/" and src.startswith("//", i):
            line_end = src.find("\n", i + 2)
            i = n if line_end == -1 else line_end
            kind = "line_comment"
        elif ch == "/" and src.startswith("/*", i):
            comment_end = src.find("*/", i + 2)
            i = n if comment_end == -1 else comment_end + 2
            kind = "block_comment"
        elif ch == "#" and _is_directive_start(src, i):
            line_end = src.find("\n", i)
            i = n if line_end == -1 else line_end
            kind = "directive"
        elif ch == '"':
            i += 1
            while i < n and src[i] != '"' and src[i] != "\n":
                i += 1
            if i < n and src[i] == '"':
                i += 1
            kind = "string"
        elif _is_ident_start(ch):
            i += 1
            while i < n and _is_ident_part(src[i]):
                i += 1
            kind = "ident"
        elif _is_digit(ch):
            i += 1
            while i < n and _is_digit(src[i]):
                i += 1
            if i + 1 < n and src[i] == "." and _is_digit(src[i + 1]):
                i += 1
                while i < n and _is_digit(src[i]):
                    i += 1
            kind = "number"
        else:
            i += 1
            kind = "punct"

        tokens.append(Token(kind=kind, text=src[start:i], start=start, end=i))

    return tokens


def _matching_parens(tokens: list[Token]) -> dict[int, int]:
    """Map each opening-paren token index to its closing-paren index."""

    matches: dict[int, int] = {}
    stack: list[int] = []

    for index, token in enumerate(tokens):
        if token.kind != "punct":
            continue
        if token.text == "(":
            stack.append(index)
        elif token.text == ")" and stack:
            open_index = stack.pop()
            matches[open_index] = index

    return matches


def _call_args(
    src: str,
    tokens: list[Token],
    open_index: int,
    close_index: int,
) -> tuple[str, ...]:
    """Split the contents of a call on top-level commas."""

    inner = tokens[open_index + 1 : close_index]
    if all(token.kind == "ws" for token in inner):
        return ()

    parts: list[str] = []
    part_start = tokens[open_index].end
    depth = 0

    for index in range(open_index + 1, close_index):
        token = tokens[index]
        if token.kind != "punct":
            continue
        if token.text == "(":
            depth += 1
        elif token.text == ")":
            depth -= 1
        elif token.text == "," and depth == 0:
            parts.append(src[part_start : token.start].strip())
            part_start = token.end

    parts.append(src[part_start : tokens[close_index].start].strip())
    return tuple(parts)


def find_calls(src: str, name: str | None = None) -> list[Call]:
    """Find calls in ``src`` in source order.

    A call is an identifier token followed, after optional whitespace, by
    ``"("``.  Matching parentheses and top-level argument commas are found
    from tokens, so parentheses and commas inside strings and comments do
    not affect nesting or splitting.  Calls inside strings and comments are
    not reported.  If ``name`` is given, it is compared case-insensitively.
    """

    tokens = tokenize(src)
    matches = _matching_parens(tokens)
    wanted = None if name is None else name.lower()
    calls: list[Call] = []

    for index, token in enumerate(tokens):
        if token.kind != "ident":
            continue
        if wanted is not None and token.text.lower() != wanted:
            continue

        open_index = index + 1
        while open_index < len(tokens) and tokens[open_index].kind == "ws":
            open_index += 1

        if open_index >= len(tokens):
            continue

        open_token = tokens[open_index]
        if open_token.kind != "punct" or open_token.text != "(":
            continue

        close_index = matches.get(open_index)
        if close_index is None:
            continue

        close_token = tokens[close_index]
        calls.append(
            Call(
                name=token.text,
                name_start=token.start,
                open_paren=open_token.start,
                close_paren=close_token.start,
                args=_call_args(src, tokens, open_index, close_index),
            )
        )

    return calls


def _directive_target(token: Token) -> tuple[int, str] | None:
    """Return ``(end_offset, filename)`` for a directive token."""

    text = token.text

    for quote in ('"', "'"):
        quote_start = text.find(quote)
        if quote_start == -1:
            continue
        quote_end = text.find(quote, quote_start + 1)
        if quote_end == -1:
            filename = text[quote_start + 1 :].strip()
            return (token.end, filename) if filename else None
        # The specification's worked example reports the closing-quote
        # offset as the end: '#include_ "1_1INIT.ABI"\n' -> (0, 22, ...).
        return (token.start + quote_end, text[quote_start + 1 : quote_end])

    if text.startswith("#include_"):
        rest = text[len("#include_") :]
    elif text.startswith("#include"):
        rest = text[len("#include") :]
    else:
        return None

    rest = rest.strip()
    if not rest:
        return None
    filename = rest.split()[0].strip("\"'")
    return (token.end, filename) if filename else None


def includes(src: str) -> list[tuple[int, int, str]]:
    """Return ``(start, end, filename)`` for each ``#include`` directive.

    ``start`` is the offset of the directive token and ``filename`` is the
    included filename without its surrounding quotes.
    """

    result: list[tuple[int, int, str]] = []

    for token in tokenize(src):
        if token.kind != "directive":
            continue
        target = _directive_target(token)
        if target is None:
            continue
        end, filename = target
        result.append((token.start, end, filename))

    return result


def module_header(src: str) -> tuple[str, str, int] | None:
    """Return the first ``module X;`` / ``library X;`` header in ``src``.

    The result is ``(kind, name, end)`` where ``kind`` is the lower-case
    keyword (``"module"`` or ``"library"``), ``name`` is preserved as
    written, and ``end`` is the offset just after the terminating ``";"``.
    Occurrences inside comments and strings are ignored.
    """

    significant = [
        token
        for token in tokenize(src)
        if token.kind not in {"ws", "line_comment", "block_comment"}
    ]

    for index, token in enumerate(significant[:-1]):
        if token.kind != "ident" or token.text.lower() not in {"module", "library"}:
            continue

        name_token = significant[index + 1]
        if name_token.kind != "ident":
            continue

        for following in significant[index + 2 :]:
            if following.kind == "punct" and following.text == ";":
                return (token.text.lower(), name_token.text, following.end)

        return None

    return None
