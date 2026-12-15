"""Validate the stock voice manifests and generate C++ for the renderer or one board."""

from __future__ import annotations

import argparse
import json
import re
import struct
from dataclasses import dataclass
from pathlib import Path

from . import ROOT

MAX_MANIFEST_BYTES = 16384
SPECTRAL = {
    "choir": "Choir",
    "wraith": "Wraith",
    "swarm": "Swarm",
    "haunting": "Haunting",
    "oracle": "Oracle",
}


def unique_object(pairs: list[tuple[str, object]]) -> dict[str, object]:
    """Reject duplicate keys before the JSON decoder can discard a value."""
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate key {key!r}")
        result[key] = value
    return result


def fields(obj: object, *expected: str) -> None:
    """Require all listed fields and reject unknown ones."""
    if not isinstance(obj, dict) or set(obj) != set(expected):
        raise ValueError(f"expected exactly these fields: {', '.join(expected)}")


def number(value: object, low: float, high: float) -> float:
    """Return an in-range number at the precision the Teensy uses."""
    if (type(value) is int or type(value) is float) and low <= value <= high:
        return struct.unpack("f", struct.pack("f", value))[0]
    raise ValueError(f"expected a number in [{low}, {high}], got {value!r}")


def pair(value: object) -> tuple[object, object]:
    """Read a two-element array from the manifest."""
    if not isinstance(value, list) or len(value) != 2:
        raise ValueError("expected a pair of values")
    return value[0], value[1]


def initializer(engine: str, params: dict[str, object]) -> str:
    """Validate the engine settings and emit a C++ initializer."""
    if engine == "metallic":
        fields(params, "ringHz", "tapSamples", "feedback")
        hz = number(params["ringHz"], 1, 20000)
        a, b = pair(params["tapSamples"])
        if any(type(t) is not int or not 1 <= t <= 128 for t in (a, b)):
            raise ValueError("tapSamples must be integers from 1 to 128")
        x, y = (number(v, -1, 1) for v in pair(params["feedback"]))
        if number(abs(x) + abs(y), 0, 2) >= 1:
            raise ValueError("absolute feedback gains must sum to less than one")
        return (
            "voicechanger::Metallic{voicechanger::Metallic::Preset{"
            f"{hz}f, {{{a}, {b}}}, {{{x}f, {y}f}}" + "}}"
        )
    if engine not in SPECTRAL:
        raise ValueError(f"unknown engine {engine!r}")
    fields(params, "attackMs", "releaseMs", "gateDbfs")
    attack = number(params["attackMs"], 0, 1000)
    release = number(params["releaseMs"], 0, 5000)
    gate = number(params["gateDbfs"], -96, 0)
    return f"voicechanger::{SPECTRAL[engine]}{{{attack}f, {release}f, {gate}f}}"


@dataclass(frozen=True)
class Voice:
    """A validated preset shared by the renderer and firmware build."""

    id: str
    name: str
    revision: int
    description: str
    engine: str
    engine_version: int
    parameters: dict[str, object]
    expression: str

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
            "engine": self.engine,
            "engineVersion": self.engine_version,
            "parameters": self.parameters,
        }

    @property
    def stem(self) -> str:
        """Return the versioned filename stem for this voice."""
        return f"{self.id}-r{self.revision}"

    @classmethod
    def read(cls, path: Path) -> Voice:
        """Load a voice from its manifest and validate the directory name."""
        if path.is_symlink() or path.parent.is_symlink() or not path.is_file():
            raise ValueError("expected a regular voice.json file")
        if path.stat().st_size > MAX_MANIFEST_BYTES:
            raise ValueError("manifest exceeds 16 KiB")
        return cls.parse(path.read_text(encoding="utf-8"), path.parent.name)

    @classmethod
    def parse(cls, text: str, expected_id: str) -> Voice:
        """Validate a manifest before using it or saving a new preset."""
        if len(text.encode("utf-8")) > MAX_MANIFEST_BYTES:
            raise ValueError("manifest exceeds 16 KiB")
        doc = json.loads(text, object_pairs_hook=unique_object)
        fields(
            doc,
            "schema",
            "id",
            "name",
            "revision",
            "description",
            "engine",
            "engineVersion",
            "parameters",
        )
        for key in ("schema", "engineVersion", "revision"):
            if type(doc[key]) is not int or not 1 <= doc[key] <= 65535:
                raise ValueError(f"invalid {key}")
        if doc["schema"] != 1 or doc["engineVersion"] != 1:
            raise ValueError("only schema 1 and engine version 1 are supported")
        for key in ("id", "name", "engine", "description"):
            if not isinstance(doc[key], str) or not doc[key].strip():
                raise ValueError(f"expected nonempty {key}")
        if (
            not re.fullmatch(r"[a-z][a-z0-9-]{0,47}", doc["id"])
            or doc["id"] != expected_id
            or doc["id"] == "passthrough"
        ):
            raise ValueError("id must match the directory and cannot be passthrough")
        return cls(
            doc["id"],
            doc["name"],
            doc["revision"],
            doc["description"],
            doc["engine"],
            doc["engineVersion"],
            doc["parameters"],
            initializer(doc["engine"], doc["parameters"]),
        )

    def create_variant(
        self,
        directory: Path,
        voice_id: str,
        name: str,
        description: str,
        overrides: dict[str, object],
    ) -> Path:
        """Create a validated revision 1 preset without replacing existing files."""
        manifest = {
            "schema": 1,
            "id": voice_id,
            "name": name,
            "revision": 1,
            "engine": self.engine,
            "engineVersion": self.engine_version,
            "description": description,
            "parameters": self.parameters | overrides,
        }
        text = json.dumps(manifest, indent=2, ensure_ascii=False) + "\n"
        voice = Voice.parse(text, voice_id)
        path = directory / voice.id / "voice.json"
        path.parent.mkdir()
        with path.open("x", encoding="utf-8", newline="\n") as output:
            output.write(text)
        return path


PASSTHROUGH = Voice(
    "passthrough",
    "Passthrough",
    1,
    "Unprocessed microphone.",
    "passthrough",
    1,
    {},
    "voicechanger::PassThrough{}",
)


def catalogue(directory: Path = ROOT / "voices") -> list[Voice]:
    """Load stock voices in directory order, without the passthrough image."""
    voices = []
    for path in sorted(directory.glob("*/voice.json")):
        try:
            voices.append(Voice.read(path))
        except ValueError as error:
            raise ValueError(f"{path}: {error}") from error
    if not voices:
        raise ValueError(f"no voices in {directory}")
    return voices


def host_header(voices: list[Voice]) -> str:
    """Generate the renderer's preset list and voice selection code."""
    presets = json.dumps([v.preset() for v in voices], sort_keys=True)
    ids = ", ".join(json.dumps(v.id) for v in voices)
    lines = [
        "#pragma once",
        '#include "Metallic.h"',
        '#include "SpectralVoices.h"',
        "#include <string>",
        "",
        f'inline constexpr char stockPresets[] = R"json({presets})json";',
        f"inline constexpr const char *stockVoiceIds[] = {{{ids}}};",
        "",
        "template <typename Render>",
        "bool renderVoice(const std::string &id, Render render)",
        "{",
    ]
    for voice in voices:
        lines.extend(
            [
                f'  if (id == "{voice.id}") {{',
                f"    render({voice.expression});",
                "    return true;",
                "  }",
            ]
        )
    return "\n".join([*lines, "  return false;", "}", ""])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("header", type=Path)
    args = parser.parse_args()
    try:
        text = host_header(catalogue())
        if not args.header.exists() or args.header.read_text() != text:
            args.header.write_text(text, encoding="utf-8")
    except (OSError, ValueError) as error:
        parser.error(str(error))
