from dataclasses import dataclass


@dataclass(frozen=True)
class Token:
    kind: str        # "ident","number","string","comment","directive","punct","ws"
    text: str
    start: int
    end: int


def tokenize(src: str) -> list[Token]:
    """Lossless: "".join(t.text) == src."""
    raise NotImplementedError


@dataclass(frozen=True)
class Call:
    name: str        # lower-case
    name_start: int
    open_paren: int
    close_paren: int
    args: tuple[str, ...]   # raw argument text, stripped


def find_calls(src: str, name: str | None = None) -> list[Call]:
    raise NotImplementedError


def includes(src: str) -> list[tuple[int, int, str]]:
    """(start, end, filename) of #include_ "x"."""
    raise NotImplementedError


def module_header(src: str) -> tuple[str, str, int] | None:
    """(kind "module"/"library", name, end offset)."""
    raise NotImplementedError
