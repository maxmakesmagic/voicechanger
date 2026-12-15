"""Shared build rules for the effects in a voice layer."""

from pathlib import Path
from typing import ClassVar

from . import SRC
from .validation import ManifestModel


class Effect(ManifestModel):
    """Start a layer from microphone samples or a speech event.

    Start a new layer for sounds that replace their input, such as a
    pitch-following tone. List the processor's C++ files in `files`.
    The firmware builder copies them only if the layer is audible.
    """

    first_only: ClassVar[bool] = True
    files: ClassVar[tuple[str, ...]] = ("VoiceEffects.h",)

    def sources(self) -> set[Path]:
        """Include the effect and the shared stage definitions."""
        return {SRC / name for name in self.files}


class Filter(Effect):
    """Change the sound already in a layer.

    A filter can act on the microphone at the start of a layer or on
    whatever the previous stage produced. Put filters in the order
    in which you want to hear their changes.
    """

    first_only = False


class ToneFilter(Filter):
    """Change the level or tone of the incoming samples.

    Use these filters to shape a voice without replaying earlier words.
    For example, apply a band-pass filter before adding radio static.
    """

    files = ("VoiceEffects.h", "ToneEffects.h")


class DelayFilter(Filter):
    """Combine the current input with a history of earlier samples.

    Use a separate instance in each layer so that echoes from one layer
    cannot get into another. Longer delays need more memory on the board.
    """

    files = ("VoiceEffects.h", "DelayEffects.h")


class PitchEffect(Effect):
    """Change pitch or the resonances that give vowels their character.

    Start a layer with one of these processors. They look at overlapping
    windows of speech, so the pipeline delays the other layers by 896
    samples to keep the words in sync.
    """

    files = (
        "VoiceEffects.h",
        "PitchEffects.h",
        "PitchShiftFFT.h",
        "PitchShiftFFT.cpp",
    )
