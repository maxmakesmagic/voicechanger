"""Voice stages for changing vowel resonances and musical pitch."""

from typing import Literal, Union

from pydantic import Field

from .stages import PitchEffect
from .validation import Number, float32


class FormantShift(PitchEffect):
    """Change the apparent size of the speaker while keeping the same note.

    Start a layer with {"effect": "formant_shift", "ratio": 0.8}. This
    lowers the resonances that give vowels their character by 20 percent,
    like speaking through a longer vocal tract. Try 1.25 for a smaller,
    brighter voice. The ratio runs from 0.5 to 2, with 1 unchanged.
    """

    effect: Literal["formant_shift"]
    ratio: Number = Field(ge=0.5, le=2)

    def initializer(self) -> str:
        """Emit the multiplier for vowel resonances."""
        return f"voicechanger::FormantShift{{{float32(self.ratio)}f}}"


class PitchQuantizer(PitchEffect):
    """Pull the voice toward the nearest musical note.

    Start a layer with {"effect": "pitch_quantizer", "strength": 1} for
    a stepped, electronic sound. The notes are one semitone apart, with
    A tuned to 440 Hz. A strength of 0.5 moves halfway to the note and
    0 leaves the pitch alone. Consonants with no clear pitch stay untuned.
    """

    effect: Literal["pitch_quantizer"]
    strength: Number = Field(ge=0, le=1)

    def initializer(self) -> str:
        """Emit the fraction of the pitch correction to apply."""
        return f"voicechanger::PitchQuantizer{{{float32(self.strength)}f}}"


class Harmony(PitchEffect):
    """Have a second voice speak the same words at a different pitch.

    Start a layer with {"effect": "harmony", "semitones": 7, "mix": 0.4}
    for a voice a perfect fifth above the speaker. Use −12 for an octave
    below or 12 for an octave above. Both voices arrive together. The mix
    goes from the original voice alone at 0 to the second voice alone at 1.
    """

    effect: Literal["harmony"]
    semitones: Number = Field(ge=-12, le=12)
    mix: Number = Field(ge=0, le=1)

    def initializer(self) -> str:
        """Emit the musical interval and the level of the second voice."""
        return (
            f"voicechanger::Harmony{{{float32(self.semitones)}f, {float32(self.mix)}f}}"
        )


PitchStage = Union[FormantShift, PitchQuantizer, Harmony]
