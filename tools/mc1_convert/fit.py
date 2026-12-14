from dataclasses import dataclass


@dataclass
class FitField:
    kind: str                     # "st","b","c","uc","s","us","l","ul","f" (array: "l[12]" -> kind "l", count 12)
    name: str                     # as written, whitespace-trimmed (may contain spaces)
    value: object                 # str | int | float | bool | list
    count: int | None = None      # array length when written as kind[n]


class FitDoc:
    order: list[str]
    errors: list[str]

    def __init__(self) -> None:
        raise NotImplementedError

    def has_block(self, block: str) -> bool:
        raise NotImplementedError

    def block(self, block: str) -> dict[str, FitField]:
        """Keys lower-case; KeyError if absent."""
        raise NotImplementedError

    def get(self, block: str, key: str, default: object = None) -> object:
        raise NotImplementedError


def parse_fit(text: str) -> FitDoc:
    raise NotImplementedError


FitBlock = tuple[str, list[tuple[str, str, object]]]                  # (block, [(kind, name, value)])


def write_fit(blocks: list[FitBlock]) -> str:
    raise NotImplementedError
