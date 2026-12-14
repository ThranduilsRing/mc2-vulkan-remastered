"""Naming rules for files converted from MechCommander 1 to MechCommander 2.

Converted files must never reuse a stock MC2 name: stock MC2 already ships
files such as ``missions/m0101.*`` and ``warriors/oconst.abi``,
``unitconst.abi``, ``ubinit.abi``, ``pbrain.abl`` and ``unipbrain.abl``.
Prefixing converted names with ``mc1_`` therefore keeps them distinct.

There are two deliberate exceptions, where reuse is intended:

* ``pbrain`` -- the stock player brain is reused as-is.
* ``misconst.abi`` -- the stock file is reused because the MC1 and MC2
  name sets are identical.
"""

import os
import re

from .errors import ConvertError

__all__ = [
    "STOCK_RESERVED",
    "ConvertError",
    "mission_stem",
    "brain_name",
    "include_name",
    "check_collision",
]

STOCK_RESERVED = frozenset({"m0101","mc2_01","pbrain","unipbrain","misconst","oconst","unitconst","ubinit","orders","miscfunc","corebrain"})

_DELIBERATE_REUSES = frozenset({"pbrain", "misconst"})

_MISSION_PATTERN = re.compile(r"^mis(\d{4})$", re.IGNORECASE)


def mission_stem(mc1_scenario: str) -> str:
    """Return the converted stem for an MC1 scenario name.

    A standard MC1 scenario such as ``"mis0101"`` becomes ``"mc1_0101"``.
    Anything that does not match ``^mis(\\d{4})$`` case-insensitively
    (e.g. ``"e3_0101a"`` or ``"MCXS0426"``) is simply prefixed and
    lower-cased.
    """
    match = _MISSION_PATTERN.match(mc1_scenario)
    if match is not None:
        return f"mc1_{match.group(1)}"
    return "mc1_" + mc1_scenario.lower()


def brain_name(mc1_brain: str) -> str:
    """Return the converted MC2 brain name for an MC1 brain.

    ``"pbrain"`` in any case reuses the stock player brain. Every other
    brain is prefixed and lower-cased so that it cannot collide with a
    stock brain such as ``unipbrain``.
    """
    if mc1_brain.lower() == "pbrain":
        return "pbrain"
    return "mc1_" + mc1_brain.lower()


# S3 (12-14): MIS0101's brains use only what the stock copies define, so these four map to stock.
_STOCK_INCLUDES = frozenset({"misconst.abi", "oconst.abi", "unitconst.abi", "ubinit.abi"})


def include_name(mc1_include: str) -> str:
    """Return the converted MC2 include name for an MC1 include.

    ``"misconst.abi"`` in any case reuses the stock file, since the MC1
    and MC2 name sets are identical. Every other include is prefixed and
    lower-cased so that it cannot collide with a stock include such as
    ``oconst.abi``.
    """
    if mc1_include.lower() in _STOCK_INCLUDES:
        return mc1_include.lower()
    return "mc1_" + mc1_include.lower()


def _stem(name: str) -> str:
    """Return *name* lower-cased, without any directory or extension."""
    basename = name.lower().replace("\\", "/").rsplit("/", 1)[-1]
    stem, _extension = os.path.splitext(basename)
    return stem


def check_collision(name: str, stock_names: set[str]) -> None:
    """Raise :class:`ConvertError` if *name* collides with a stock name.

    The comparison uses the name lower-cased and without its extension,
    against *stock_names* lower-cased (and likewise without extension).
    The deliberate reuses ``"pbrain"`` and ``"misconst"`` never raise.
    """
    stem = _stem(name)
    if stem in _DELIBERATE_REUSES:
        return None
    reserved = {_stem(stock_name) for stock_name in stock_names}
    if stem in reserved:
        raise ConvertError(
            f"converted name {name!r} collides with reserved stock MC2 name {stem!r}"
        )
    return None
