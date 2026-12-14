from dataclasses import dataclass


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
        """Scenario names 0..last_scenario, by index, never sorted by name."""
        raise NotImplementedError


def read_campaign(text: str) -> Campaign:
    raise NotImplementedError
