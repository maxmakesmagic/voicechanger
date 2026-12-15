"""Validate a layered voice and emit its C++ constructors."""

from __future__ import annotations

from pathlib import Path
from typing import Annotated, Optional, Union

from pydantic import Field, model_validator

from . import SRC
from .effects import PitchShiftStage, SourceStage, SpectralStage, VocoderStage
from .engines import ChorusEngine, Engine
from .filters import FilterStage
from .stages import PitchEffect
from .validation import ManifestModel, Number, float32

Stage = Annotated[Union[SourceStage, FilterStage], Field(discriminator="effect")]


def _stage(stage: Stage) -> str:
    if isinstance(stage, Engine):
        return f"voicechanger::EngineStage{{{stage.initializer()}}}"
    return stage.initializer()


class Layer(ManifestModel):
    """Process one copy of the microphone signal from left to right.

    Each stage in `stages` receives the previous stage's output. For example,
    put `ring_modulator` before `resonance` to make the metallic buzz ring.
    A filter can follow another stage. A source such as `spark`
    generates fresh audio, so it must come first.

    The pipeline multiplies the final samples by `gain` before it adds
    them to the other layers. Use 1 to keep the level, 0.5 to halve the
    amplitude or 0 to leave this layer out of the build.
    """

    gain: Number = Field(ge=0, le=2)
    stages: tuple[Stage, ...] = Field(min_length=1, max_length=4, strict=False)

    @model_validator(mode="after")
    def stage_order(self) -> Layer:
        """Reject sources that would discard the output of earlier stages."""
        for i, stage in enumerate(self.stages[1:], 1):
            if stage.first_only:
                raise ValueError(f"stages[{i}]: {stage.effect} must be the first stage")
        return self

    def initializer(self) -> str:
        """Emit the stages in their declared order."""
        chain = ", ".join(_stage(stage) for stage in self.stages)
        return f"voicechanger::Layer{{{float32(self.gain)}f, {chain}}}"


class PipelineEngine(Engine):
    """Mix several effects that all start with the same microphone input.

    Set `engine` to `pipeline` and use this example for `parameters` to
    hear your words with a quieter tone one octave below your voice.

        {"layers": [
            {"gain": 0.8, "stages": [{"effect": "dry"}]},
            {"gain": 0.3, "stages": [{"effect": "harmonic", "ratio": 0.5}]}
        ]}

    Use separate layers to hear two sounds together. Put stages in the
    same layer to feed one effect into the next. All layers share the
    same speech measurements, so an effect in one layer cannot trigger
    a sound in another. The final mix softens loud peaks. Add `chorus`
    beside `layers` to spread that mix across two speakers.
    """

    layers: tuple[Layer, ...] = Field(min_length=1, max_length=6, strict=False)
    chorus: Optional[ChorusEngine] = Field(  # noqa: UP045 - Pydantic reads this on Python 3.9
        default=None, exclude_if=lambda value: value is None
    )

    @model_validator(mode="after")
    def resource_limits(self) -> PipelineEngine:
        """Validate all declared stages, including muted layers."""
        if sum(len(layer.stages) for layer in self.layers) > 10:
            raise ValueError("a pipeline can have at most 10 stages")
        transforms = (SpectralStage, PitchShiftStage, VocoderStage, PitchEffect)
        if sum(isinstance(layer.stages[0], transforms) for layer in self.layers) > 1:
            raise ValueError(
                "use at most one spectral, vocoder, pitch or formant processor"
            )
        if not self.active_layers:
            raise ValueError("at least one layer must have nonzero gain")
        return self

    @property
    def active_layers(self) -> tuple[Layer, ...]:
        """Omit muted layers so they add no code, latency or processing."""
        return tuple(layer for layer in self.layers if float32(layer.gain))

    def sources(self) -> set[Path]:
        """Include the pipeline and the processors used by its active layers."""
        sources = {SRC / "VoicePipeline.h", SRC / "SpeechAnalysis.h"}
        if self.chorus:
            sources.update(self.chorus.sources())
        for layer in self.active_layers:
            for stage in layer.stages:
                sources.update(stage.sources())
        return sources

    def initializer(self) -> str:
        """Build the same set of layers on the desktop and the board."""
        layers = (layer.initializer() for layer in self.active_layers)
        mono = "voicechanger::VoicePipeline{" + ", ".join(layers) + "}"
        if self.chorus:
            return f"voicechanger::StereoOutput{{{mono}, {self.chorus.initializer()}}}"
        return mono
