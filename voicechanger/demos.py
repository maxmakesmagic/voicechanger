"""Describe listening examples that each exercise one effect."""

from pathlib import Path

from pydantic import Field, TypeAdapter

from .pipeline import Layer, PipelineEngine, Stage
from .validation import ManifestModel

DEMOS = Path(__file__).with_name("demos.json")


class Demo(ManifestModel):
    """Play a single stage on the same recording as the other examples.

    Add an entry to demos.json with the stage settings from a layer. The
    renderer uses the stage on its own at normal volume. For example, a
    subharmonic demo plays just the low tone that follows the speaker.
    Demos have no firmware, revision numbers or board memory budgets.
    """

    id: str = Field(pattern=r"^[a-z][a-z0-9-]{0,47}$")
    name: str = Field(min_length=1)
    description: str = Field(min_length=1)
    stage: Stage

    @property
    def engine(self) -> PipelineEngine:
        """Exercise the same pipeline that a voice uses."""
        return PipelineEngine(layers=(Layer(gain=1, stages=(self.stage,)),))

    def preset(self) -> dict[str, object]:
        """Identify the audio independently of the display text."""
        return self.model_dump(mode="json", by_alias=True, include={"id", "stage"})


def demos(path: Path = DEMOS) -> list[Demo]:
    """Read the examples in listening order and reject duplicate WAV names."""
    entries = TypeAdapter(list[Demo]).validate_json(path.read_bytes())
    if not entries or len({entry.id for entry in entries}) != len(entries):
        raise ValueError("the demo list needs at least one entry and unique IDs")
    return entries
