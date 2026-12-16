"""Convert raw MC1 briefing bytes to plain-text lines."""

import re

__all__ = ["briefing_lines"]

# Order matters: %fc<digit> must be tried before %f<letter> so that a
# colour code is not consumed as the font code %fc.
_MARKUP_RE = re.compile(r"%fc\d|%f[a-z]|%t\d+|%c")


def briefing_lines(raw: bytes) -> list[str]:
    """Decode *raw* MC1 briefing markup into a list of text lines.

    The bytes are decoded as latin-1 and every carriage return / line
    feed is deleted, since physical line breaks carry no meaning.
    Markup codes (%fc<digit>, %f<letter>, %t<digits> and %c) are then
    removed, the remainder is split on the "%n" newline marker, trailing
    whitespace is stripped from each line, and trailing empty lines are
    dropped (interior empty lines are kept).
    """
    text = raw.decode("latin-1").replace("\r", "").replace("\n", "")
    text = _MARKUP_RE.sub("", text)
    lines = [line.rstrip() for line in text.split("%n")]
    while lines and lines[-1] == "":
        lines.pop()
    return lines


def briefing_fields(raw: bytes, *, source_file: str) -> dict[str, str]:
    """Reserve Blurb/Blurb2 fields from source briefing bytes with provenance.

    The caller will retain source_file in the conversion manifest; no existing
    mission emitter calls this placeholder.
    """
    # TODO(MC1-23): Preserve MC1 dispatch text and its source provenance.
    raise NotImplementedError("MC1-23")
