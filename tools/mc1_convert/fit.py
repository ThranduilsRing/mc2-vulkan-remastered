"""Parser and writer for MechCommander FIT text files.

FIT files are INI-like text files used by MechCommander 1 and 2.  This
module implements the parser/writer used by the conversion tools: block
headers in square brackets, typed fields, ``//`` comments outside double
quotes, and the ``FITini``/``FITend`` sentinels.
"""

from __future__ import annotations

import re
from dataclasses import dataclass

from .errors import ConvertError

__all__ = [
    "ConvertError",
    "FitBlock",
    "FitDoc",
    "FitField",
    "parse_fit",
    "write_fit",
]


class _MissingType:
    """Sentinel type distinguishing an omitted default from ``None``."""

    __slots__ = ()

    def __repr__(self) -> str:
        return "_MISSING"

    def __bool__(self) -> bool:
        return False


_MISSING = _MissingType()


@dataclass
class FitField:
    kind: str
    name: str
    value: object
    count: int | None = None


FitBlock = tuple[str, list[tuple[str, str, object]]]


class FitDoc:
    """In-memory representation of a parsed FIT document."""

    def __init__(self) -> None:
        self.order: list[str] = []
        self.errors: list[str] = []
        self._blocks: dict[str, dict[str, FitField]] = {}

    def has_block(self, block: str) -> bool:
        """Return whether *block* exists, using case-insensitive lookup."""
        return block.lower() in self._blocks

    def block(self, block: str) -> dict[str, FitField]:
        """Return the field mapping for *block*.

        Raises:
            KeyError: If the block is absent.
        """
        try:
            return self._blocks[block.lower()]
        except KeyError:
            raise KeyError(block) from None

    def get(
        self,
        block: str,
        key: str,
        default: object = _MISSING,
    ) -> object:
        """Return the value for *key* in *block*.

        Block and key lookup are case-insensitive.  If the block or key is
        absent, *default* is returned when one was supplied; otherwise a
        ``KeyError`` is raised.
        """
        block_fields = self._blocks.get(block.lower())
        if block_fields is None:
            if default is not _MISSING:
                return default
            raise KeyError(block)

        field = block_fields.get(key.lower())
        if field is None:
            if default is not _MISSING:
                return default
            raise KeyError(key)

        return field.value


_FIELD_RE = re.compile(
    r"^(uc|us|ul|st|b|c|s|l|f)(?:\[\s*(\d+)\s*\]\s*|\s+)(.+?)\s*=\s*(.*)$"
)


def _strip_comment(line: str) -> str:
    """Remove a ``//`` comment occurring outside double quotes."""
    in_quotes = False
    index = 0
    while index < len(line):
        character = line[index]
        if character == '"':
            in_quotes = not in_quotes
        elif (
            not in_quotes
            and character == "/"
            and index + 1 < len(line)
            and line[index + 1] == "/"
        ):
            return line[:index]
        index += 1
    return line


def _convert_value(kind: str, text: str) -> object:
    """Convert one raw FIT value according to its field kind."""
    text = text.strip()

    if kind == "st":
        if '"' in text:
            first = text.find('"')
            last = text.rfind('"')
            return text[first + 1 : last]
        return text

    if kind == "b":
        lowered = text.lower()
        if lowered == "true":
            return True
        if lowered == "false":
            return False
        raise ValueError(f"invalid boolean value: {text!r}")

    if kind == "f":
        return float(text)

    return int(text, 0)


def parse_fit(text: str) -> FitDoc:
    """Parse FIT *text* into a :class:`FitDoc`.

    Raises:
        ConvertError: If the first non-blank line does not start with
            ``FITini``.
    """
    doc = FitDoc()
    normalised = text.replace("\r\n", "\n").replace("\r", "\n")

    current_block: dict[str, FitField] | None = None
    seen_fitini = False

    for raw_line in normalised.split("\n"):
        stripped = raw_line.strip()

        if not seen_fitini:
            if not stripped:
                continue
            if stripped.startswith("FITini"):
                seen_fitini = True
                continue
            raise ConvertError("FIT text must start with FITini")

        line = _strip_comment(raw_line)
        stripped = line.strip()
        if not stripped:
            continue

        if stripped.startswith("FITend"):
            break

        if stripped.startswith("["):
            closing = stripped.find("]")
            if closing == -1:
                doc.errors.append(f"malformed block header: {stripped}")
                continue

            block_name = stripped[1:closing].strip()
            block_key = block_name.lower()
            if block_key not in doc._blocks:
                doc._blocks[block_key] = {}
                doc.order.append(block_name)
            current_block = doc._blocks[block_key]
            continue

        match = _FIELD_RE.match(stripped)
        if match is None:
            doc.errors.append(f"unrecognised FIT line: {stripped}")
            continue

        kind, count_text, field_name, value_text = match.groups()
        field_name = field_name.strip()
        value_text = value_text.strip()

        if current_block is None:
            doc.errors.append(f"FIT field before any block: {stripped}")
            continue

        count = int(count_text) if count_text is not None else None

        try:
            if count is not None:
                item_texts = [
                    item.strip()
                    for item in value_text.split(",")
                    if item.strip() != ""
                ]
                value: object = [
                    _convert_value(kind, item) for item in item_texts
                ]
            else:
                value = _convert_value(kind, value_text)
        except ValueError as exc:
            doc.errors.append(
                f"could not convert FIT value in line {stripped!r}: {exc}"
            )
            value = value_text

        current_block[field_name.lower()] = FitField(
            kind=kind,
            name=field_name,
            value=value,
            count=count,
        )

    if not seen_fitini:
        raise ConvertError("FIT text must start with FITini")

    return doc


def _boolean_value(value: object) -> bool:
    """Interpret *value* as a bool for writing a ``b`` field."""
    if isinstance(value, str):
        lowered = value.strip().lower()
        if lowered == "true":
            return True
        if lowered == "false":
            return False
    return bool(value)


def _format_list_item(kind: str, value: object) -> str:
    kind_lower = kind.lower()

    if kind_lower == "b":
        return "TRUE" if _boolean_value(value) else "FALSE"

    if kind_lower == "f" or isinstance(value, float):
        return f"{float(value):.6f}"

    if isinstance(value, bool):
        return str(int(value))

    return str(value)


def _format_field(kind: str, name: str, value: object) -> str:
    """Format one field line for :func:`write_fit`."""
    if isinstance(value, (list, tuple)):
        items = ",".join(_format_list_item(kind, item) for item in value)
        return f"{kind}[{len(value)}] {name} = {items}"

    kind_lower = kind.lower()

    if kind_lower == "st":
        return f'{kind} {name} = "{value}"'

    if kind_lower == "b":
        boolean_text = "TRUE" if _boolean_value(value) else "FALSE"
        return f"{kind} {name} = {boolean_text}"

    if kind_lower == "f":
        return f"{kind} {name} = {float(value):.6f}"

    if isinstance(value, str):
        int_value = int(value.strip(), 0)
    else:
        int_value = int(value)  # type: ignore[arg-type]
    return f"{kind} {name} = {int_value}"


def write_fit(blocks: list[FitBlock]) -> str:
    """Serialise *blocks* as FIT text with CRLF line endings."""
    chunks: list[str] = []

    for block_name, fields in blocks:
        lines = [f"[{block_name}]"]
        lines.extend(
            _format_field(kind, field_name, value)
            for kind, field_name, value in fields
        )
        chunks.append("\r\n".join(lines) + "\r\n")

    return "FITini\r\n\r\n" + "\r\n".join(chunks) + "FITend\r\n"
