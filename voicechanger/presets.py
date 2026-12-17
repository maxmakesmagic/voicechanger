"""Validate the stock voice manifests and generate C++ for the renderer or one board."""

from __future__ import annotations

import argparse
import json
import re
import subprocess
from collections.abc import Sequence
from pathlib import Path
from typing import Annotated, Literal, Union

import json5
from pydantic import Field, TypeAdapter

from . import ROOT, SRC
from .demos import Demo, demos
from .engines import (
    ChorusEngine,
    Engine,
    MetallicEngine,
    PitchShiftEngine,
    PreverbEngine,
    SpectralEngine,
    VocoderEngine,
)
from .pipeline import PipelineEngine
from .validation import ManifestModel

# Strict integers also reject true and 1.0, which compare equal to 1.
Version = Annotated[int, Field(ge=1, le=1)]
Text = Annotated[str, Field(pattern=re.compile(r"\S"))]


class Voice(ManifestModel):
    """Load a voice once and use the same settings for a preview and a board.

    For example, `Voice.read(ROOT / "voices/choir/voice.json5")` reads a
    preset from disk. The field `engine` selects a processor type.
    Python stores that short name in `voice.engine_tag` and turns the
    `parameters` object into `voice.engine`.

    Use `voice.expression` to build the processor in C++ and `voice.preset()`
    to compare the settings in the renderer and the firmware. A display
    name can change without changing the sound.
    """

    schema_version: Version = Field(alias="schema")
    id: str = Field(pattern=r"^[a-z][a-z0-9-]{0,47}$")
    name: Text
    revision: int = Field(ge=1, le=65535)
    description: Text
    engine_tag: str = Field(alias="engine")
    engine_version: Version
    engine: Engine = Field(alias="parameters")

    @property
    def expression(self) -> str:
        """Construct the processor from its validated settings."""
        return self.engine.initializer()

    @property
    def size_budget(self) -> str:
        """Use a separate memory limit for each choice of components."""
        return self.id

    def image_name(self, board: str) -> str:
        """Return the firmware filename for this revision and board."""
        return f"{self.stem}-{board}.hex"

    def image_info(self, board: str) -> dict[str, object]:
        """Identify the firmware file and the settings it must contain."""
        return {
            **self.preset(),
            "file": self.image_name(board),
            "board": board,
        }

    def preset(self) -> dict[str, object]:
        """Return the settings that must match between the preview and firmware."""
        return {
            "voice": self.id,
            "revision": self.revision,
            "engine": self.engine_tag,
            "engineVersion": self.engine_version,
            "parameters": self.engine.model_dump(mode="json", by_alias=True),
        }

    @property
    def stem(self) -> str:
        """Return the versioned filename stem for this voice."""
        return f"{self.id}-r{self.revision}"

    @staticmethod
    def read(path: Path) -> Voice:
        """Load a voice from its manifest and validate the directory name."""
        if path.is_symlink() or path.parent.is_symlink() or not path.is_file():
            raise ValueError("expected a regular voice.json5 file")
        if path.stat().st_size > 16384:
            raise ValueError("manifest exceeds 16 KiB")
        doc = json5.loads(path.read_text(encoding="utf-8"), allow_duplicate_keys=False)
        voice = MANIFEST.validate_python(doc)
        if voice.id != path.parent.name or voice.id == "passthrough":
            raise ValueError("id must match the directory and cannot be passthrough")
        return voice


class FixedEngineVoice(Voice):
    """Share a memory limit when settings only change parameter values.

    All presets of the same fixed engine compile the same processors.
    The colon in the key keeps these limits separate from the voice IDs
    used for pipelines and spectral voices.
    """

    @property
    def size_budget(self) -> str:
        """Select the limit for this engine on the chosen board."""
        return f"engine:{self.engine_tag}"


class MetallicVoice(FixedEngineVoice):
    """Use one metallic processor for the entire voice.

    Start with `voices/foundry/voice.json5`. Change `parameters.ringHz`
    to adjust the buzz. See `MetallicEngine` for the two short echoes.
    """

    engine_tag: Literal["metallic"] = Field(alias="engine")
    engine: MetallicEngine = Field(alias="parameters")


class SpectralVoice(Voice):
    """Use a vocoder to give a sound the shape of your words.

    Compare `voices/choir/voice.json5` with `voices/wraith/voice.json5`.
    The first shapes a chord and the second shapes noise. Both use the
    same `spectral` tag. See `SpectralEngine` for the settings.
    """

    engine_tag: Literal["spectral"] = Field(alias="engine")
    engine: SpectralEngine = Field(alias="parameters")


class PipelineVoice(Voice):
    """Mix a voice from several independent copies of the microphone.

    Set `engine` to `pipeline` and supply `parameters.layers`. See
    `PipelineEngine` for a two-layer example that adds a lower note to
    live speech.
    """

    engine_tag: Literal["pipeline"] = Field(alias="engine")
    engine: PipelineEngine = Field(alias="parameters")


class PitchShiftVoice(FixedEngineVoice):
    """Change the pitch of the whole voice.

    Copy `voices/pitch-up/voice.json5` and set `parameters.ratio`. The same
    processor handles upward and downward shifts.
    """

    engine_tag: Literal["pitch_shift"] = Field(alias="engine")
    engine: PitchShiftEngine = Field(alias="parameters")


class PreverbVoice(FixedEngineVoice):
    """Use the layered voice and stereo room from `voices/lich/voice.json5`."""

    engine_tag: Literal["preverb"] = Field(alias="engine")
    engine: PreverbEngine = Field(alias="parameters")


class VocoderVoice(FixedEngineVoice):
    """Use the original vocoder on its own.

    Start with `voices/vocoder/voice.json5`. Change the note with
    `parameters.carrierHz` or mix in noise with `parameters.noiseMix`.
    """

    engine_tag: Literal["vocoder"] = Field(alias="engine")
    engine: VocoderEngine = Field(alias="parameters")


class ChorusVoice(FixedEngineVoice):
    """Create a stereo voice from one microphone.

    Start with `voices/chorus/voice.json5`. Listen on two speakers or
    headphones to hear the delayed copies move in opposite directions.
    """

    engine_tag: Literal["chorus"] = Field(alias="engine")
    engine: ChorusEngine = Field(alias="parameters")


Manifest = Annotated[
    Union[
        MetallicVoice,
        SpectralVoice,
        PipelineVoice,
        PitchShiftVoice,
        PreverbVoice,
        VocoderVoice,
        ChorusVoice,
    ],
    Field(discriminator="engine_tag"),
]
MANIFEST = TypeAdapter(Manifest)


class PassThrough(Engine):
    """Send the original microphone signal to the output for recovery.

    Use the built-in `PASSTHROUGH` voice to build the recovery image.
    The catalogue plays the original recording for this entry. It takes
    no settings and cannot appear as the engine in a user manifest.
    """

    def sources(self) -> set[Path]:
        """Include only the direct microphone path."""
        return {SRC / "PassThrough.h"}

    def initializer(self) -> str:
        """Emit the processor for the unmodified microphone signal."""
        return "voicechanger::PassThrough{}"


PASSTHROUGH = Voice.model_validate(
    {
        "schema": 1,
        "id": "passthrough",
        "name": "Passthrough",
        "revision": 1,
        "description": "Unprocessed microphone.",
        "engine": "passthrough",
        "engineVersion": 1,
        "parameters": PassThrough(),
    }
)


def catalogue(directory: Path = ROOT / "voices") -> list[Voice]:
    """Load stock voices in directory order, without the passthrough image."""
    voices = []
    for path in sorted(directory.glob("*/voice.json5")):
        try:
            voices.append(Voice.read(path))
        except ValueError as error:
            raise ValueError(f"{path}: {error}") from error
    if not voices:
        raise ValueError(f"no voices in {directory}")
    return voices


def generate_tables(voices: Sequence[Voice], directory: Path) -> None:
    """Generate the shared filter tables only for builds that use preverb."""
    if any(isinstance(voice.engine, PreverbEngine) for voice in voices):
        subprocess.run(
            [
                "uv",
                "run",
                "--no-project",
                "--script",
                ROOT / "tools/preverb_tables.py",
                directory / "PreverbTables.h",
            ],
            check=True,
        )


def host_header(voices: Sequence[Voice | Demo], *, demo: bool = False) -> str:
    """Emit separate C++ lists and render functions for voices and demos."""
    prefix = "demo" if demo else "stock"
    kind = "Demo" if demo else "Voice"
    presets = json.dumps([v.preset() for v in voices], sort_keys=True)
    ids = ", ".join(json.dumps(voice.id) for voice in voices)
    headers = {
        path.name
        for voice in voices
        for path in voice.engine.sources()
        if path.suffix == ".h"
    }
    lines = [
        "#pragma once",
        *(f'#include "{name}"' for name in sorted(headers)),
        "#include <string>",
        "",
        f'inline constexpr char {prefix}Presets[] = R"json({presets})json";',
        f"inline constexpr const char *{prefix}VoiceIds[] = {{{ids}}};",
        "",
        "template <typename Render>",
        f"bool render{kind}(const std::string &id, Render render)",
        "{",
    ]
    for voice in voices:
        lines.extend(
            [
                f'  if (id == "{voice.id}") {{',
                f"    render({voice.engine.initializer()});",
                "    return true;",
                "  }",
            ]
        )
    return "\n".join([*lines, "  return false;", "}", ""])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--demos", action="store_true", help="generate effect demos")
    mode.add_argument(
        "--schema", action="store_true", help="write JSON Schema for voice.json5"
    )
    args = parser.parse_args()
    try:
        if args.schema:
            text = json.dumps(MANIFEST.json_schema(), indent=2) + "\n"
        elif args.demos:
            text = host_header(demos(), demo=True)
        else:
            voices = catalogue()
            generate_tables(voices, args.output.parent)
            text = host_header(voices)
        if not args.output.exists() or args.output.read_text() != text:
            args.output.write_text(text, encoding="utf-8")
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.error(str(error))
