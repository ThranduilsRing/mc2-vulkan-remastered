STOCK_RESERVED = frozenset({"m0101", "mc2_01", "pbrain", "unipbrain", "misconst", "oconst",
                            "unitconst", "ubinit", "orders", "miscfunc", "corebrain"})


def mission_stem(mc1_scenario: str) -> str:
    """"mis0101" -> "mc1_0101"."""
    raise NotImplementedError


def brain_name(mc1_brain: str) -> str:
    """"m0101uller" -> "mc1_m0101uller"; "pbrain" -> "pbrain"."""
    raise NotImplementedError


def include_name(mc1_include: str) -> str:
    """"1_1INIT.ABI" -> "mc1_1_1init.abi"; "misconst.abi" -> "misconst.abi"."""
    raise NotImplementedError


def check_collision(name: str, stock_names: set[str]) -> None:
    raise NotImplementedError
