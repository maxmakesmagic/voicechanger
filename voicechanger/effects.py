"""Sources that start a voice layer from the microphone or a speech event."""

from __future__ import annotations

from typing import Literal, Union

from pydantic import Field, model_validator

from .engines import MetallicEngine, PitchShiftEngine, SpectralEngine, VocoderEngine
from .pitch import PitchStage
from .stages import Effect
from .validation import Number, float32


class Dry(Effect):
    """Keep a copy of the original microphone signal.

    Use {"effect": "dry"} as the only stage in a layer. Raise the layer's
    gain if the effect in another layer makes words hard to understand.
    A dry stage also works at the start of a chain, but the first filter
    already receives the microphone signal.
    """

    effect: Literal["dry"]

    def initializer(self) -> str:
        """Emit the dry stage."""
        return "voicechanger::Dry{}"


class Servo(Effect):
    """Add a whine that rises in pitch as you speak louder.

    Put this stage first in a layer. It generates a sound like a small
    electric motor. Set `minHz` and `maxHz` to the lower and upper limits
    of the main tone in hertz (cycles per second). A quieter tone at 1.6
    times that frequency gives the sound its buzz.

    Try {"effect": "servo", "minHz": 100, "maxHz": 900}. Hold a note and
    get louder. The whine rises even if you keep singing the same note.
    Set both limits to 440 to keep the pitch steady as the sound fades in
    and out. Add a separate `dry` layer to hear your words alongside it.
    """

    effect: Literal["servo"]
    min_hz: Number = Field(ge=40, le=4000)
    max_hz: Number = Field(ge=40, le=4000)

    @model_validator(mode="after")
    def ordered_range(self) -> Servo:
        """Compare the two frequencies at the precision the board uses."""
        if float32(self.min_hz) > float32(self.max_hz):
            raise ValueError("minHz must not exceed maxHz")
        return self

    def initializer(self) -> str:
        """Emit the lower and upper frequencies of the main tone."""
        return (
            f"voicechanger::Servo{{{float32(self.min_hz)}f, {float32(self.max_hz)}f}}"
        )


class Harmonic(Effect):
    """Generate a tone that follows the note you sing.

    Put {"effect": "harmonic", "ratio": 2} first in a layer to add a
    tone one octave higher. A 160 Hz vowel produces a 320 Hz tone.
    Use 0.5 for an octave lower. The tone fades when the detector loses
    the note, for example on a whispered “s”. Keep a dry layer for speech.
    """

    effect: Literal["harmonic"]
    ratio: Number = Field(ge=0.25, le=4)

    def initializer(self) -> str:
        """Emit the pitch ratio."""
        return f"voicechanger::Harmonic{{{float32(self.ratio)}f}}"


Trigger = Literal["speech.start", "speech.end", "speech.onset"]


class Burst(Effect):
    """Play a short sound on a speech event.

    Both the crackle and the falling tone have a duration in milliseconds.
    Choose when they start with a trigger such as `speech.end`.
    """

    effect: Literal["spark", "shutdown"]
    duration_ms: Number
    trigger: Trigger

    def initializer(self) -> str:
        """Convert a speech event into the corresponding C++ trigger."""
        event = self.trigger.removeprefix("speech.").capitalize()
        return (
            f"voicechanger::{self.effect.capitalize()}{{"
            f"{float32(self.duration_ms)}f, voicechanger::Trigger::{event}}}"
        )


class Spark(Burst):
    """Play a brief crackle when the microphone detects a change in volume.

    Start a layer with the following stage to accent stressed syllables.

        {"effect": "spark", "durationMs": 32, "trigger": "speech.onset"}

    The trigger fires when a phrase starts or the volume jumps. Use
    `speech.start` or `speech.end` for the beginning or end of a phrase.
    Each burst lasts `durationMs` milliseconds and ignores new triggers
    until it finishes.
    """

    effect: Literal["spark"]
    duration_ms: Number = Field(ge=5, le=250)


class Shutdown(Burst):
    """Play a falling electronic tone, like a device switching off.

    Use this as the first stage in a layer for a sound after each phrase.

        {"effect": "shutdown", "durationMs": 170, "trigger": "speech.end"}

    The detector waits for about 150 ms of quiet before firing. Increasing
    `durationMs` lengthens the downward slide. Use `speech.start` for the
    start of a phrase or `speech.onset` to include sudden rises in volume.
    """

    effect: Literal["shutdown"]
    duration_ms: Number = Field(ge=10, le=1000)


class MetallicStage(MetallicEngine):
    """Use the metallic engine as the first stage of a layer.

    Copy the fields from a metallic voice's `parameters` beside
    `"effect": "metallic"`. Follow it with `resonance` to add more ringing.
    See `MetallicEngine` for how to tune the buzz and the echoes.
    """

    effect: Literal["metallic"]


class SpectralStage(SpectralEngine):
    """Use speech to shape a whisper or a chord in one layer.

    Add `"effect": "spectral"` to a copy of the fields in a spectral
    voice's `parameters`. Put this stage first and use it in only one layer.
    See `SpectralEngine` for how to choose the sound and mix it with speech.
    """

    effect: Literal["spectral"]


class PitchShiftStage(PitchShiftEngine):
    """Raise or lower one copy of the speaker's voice.

    Start a layer with {"effect": "pitch_shift", "ratio": 0.8} and
    blend in a dry layer for the sound of two voices speaking together.
    The pipeline delays the other layers to match the shift.
    """

    effect: Literal["pitch_shift"]


class VocoderStage(VocoderEngine):
    """Start a layer with a buzzing version of the words.

    Copy the fields from the original vocoder's `parameters` beside
    `"effect": "vocoder"`. Add a dry layer to bring back more of the
    speaker's natural voice.
    """

    effect: Literal["vocoder"]


SourceStage = Union[
    Dry,
    Servo,
    Harmonic,
    Spark,
    Shutdown,
    MetallicStage,
    SpectralStage,
    PitchShiftStage,
    VocoderStage,
    PitchStage,
]
