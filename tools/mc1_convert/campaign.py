"""Read MechCommander 1 campaign data from ``mechcmdr1.fit`` text."""

from __future__ import annotations

from dataclasses import dataclass

from tools.mc1_convert.fit import parse_fit

from .errors import ConvertError

__all__ = ["CAMPAIGNS", "Campaign", "Scenario", "Segment", "campaign_stems", "read_campaign"]


@dataclass(frozen=True)
class Scenario:
    index: int
    name: str
    operation: int | None
    mission: int | None


@dataclass(frozen=True)
class Segment:
    index: int
    state: int
    next_state: int
    next_segment: int
    movie: int
    scenario: int


@dataclass
class Campaign:
    movies: list[str]
    scenarios: list[Scenario]
    last_scenario: int
    segments: list[Segment]

    def play_order(self) -> list[str]:
        """Return scenario names for indices 0..last_scenario inclusive.

        The order is strictly index order, never alphabetical/name order:
        scenario 12 is "mis0302" whereas scenario 13 is "mis0301".
        """
        if self.last_scenario < 0:
            return []
        ordered = sorted(self.scenarios, key=lambda scenario: scenario.index)
        return [scenario.name for scenario in ordered[: self.last_scenario + 1]]


def _int_or_none(value: object) -> int | None:
    if value is None or value == "":
        return None
    try:
        return int(value)  # type: ignore[arg-type]
    except (TypeError, ValueError):
        return int(float(value))  # type: ignore[arg-type]


def _int_or_zero(value: object) -> int:
    result = _int_or_none(value)
    return 0 if result is None else result


def _str_or_empty(value: object) -> str:
    return "" if value is None else str(value)


def read_campaign(text: str) -> Campaign:
    """Parse campaign data from mechcmdr1.fit text."""
    doc = parse_fit(text)

    num_movies = _int_or_zero(doc.get("Movies", "numMovies", 0))
    movies = [
        _str_or_empty(doc.get("Movies", f"movie{i}", ""))
        for i in range(num_movies)
    ]

    num_scenarios = _int_or_zero(doc.get("Scenarios", "numScenarios", 0))
    last_scenario = _int_or_none(doc.get("Scenarios", "LastScenario", None))
    if last_scenario is None:
        last_scenario = num_scenarios - 1

    scenarios: list[Scenario] = []
    for i in range(num_scenarios):
        scenarios.append(
            Scenario(
                index=i,
                name=_str_or_empty(doc.get("Scenarios", f"Scenario{i}", "")),
                operation=_int_or_none(
                    doc.get("OpInfo", f"Scenario{i}Operation", None)
                ),
                mission=_int_or_none(
                    doc.get("OpInfo", f"Scenario{i}Mission", None)
                ),
            )
        )

    segments: list[Segment] = []
    index = 0
    while True:
        block = f"GameSegment{index}"
        try:
            state = doc.get(block, "GameState", None)
        except Exception:
            break
        if state is None or state == "":
            break
        segments.append(
            Segment(
                index=index,
                state=_int_or_zero(state),
                next_state=_int_or_zero(doc.get(block, "NextGameState", 0)),
                next_segment=_int_or_zero(doc.get(block, "NextGameSegment", 0)),
                movie=_int_or_zero(doc.get(block, "SmackerMovieId", 0)),
                scenario=_int_or_zero(doc.get(block, "ScenarioId", 0)),
            )
        )
        index += 1

    return Campaign(
        movies=movies,
        scenarios=scenarios,
        last_scenario=last_scenario,
        segments=segments,
    )


# campaign key -> (campaign FIT inside MISSION.FST, output stem prefix)
CAMPAIGNS = {"dm": ("data/missions/xmechcmdr1.fit", "mc1dm_")}


def campaign_stems(mc1_root, key: str) -> list[tuple[str, str]]:
    """(output stem, MC1 scenario) in play order for a campaign key such as ``dm``."""
    from pathlib import Path

    from .fst import Mc1Fst

    fit_name, prefix = CAMPAIGNS[key]
    fst = Mc1Fst.open(Path(mc1_root) / "MISSION.FST")
    campaign = read_campaign(fst.read(fit_name).decode("latin-1"))
    return [(f"{prefix}{i + 1:02d}", name.lower()) for i, name in enumerate(campaign.play_order())]
