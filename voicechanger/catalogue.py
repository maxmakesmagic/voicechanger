"""Assemble the playable site from the renderer and both boards' firmware."""

import argparse
import hashlib
import json
import shutil
import subprocess
import tempfile
from pathlib import Path
from typing import TypedDict

from jinja2 import Environment, FileSystemLoader, StrictUndefined

from . import ROOT
from .demos import DEMOS, Demo, demos
from .presets import PASSTHROUGH, Voice, catalogue
from .wasm import build_wasm

BOARDS = {"teensy40": "Teensy 4.0", "teensy41": "Teensy 4.1"}
TEMPLATES = Environment(
    loader=FileSystemLoader(Path(__file__).parent / "templates"),
    autoescape=True,
    undefined=StrictUndefined,
    trim_blocks=True,
    lstrip_blocks=True,
    keep_trailing_newline=True,
)


class Image(TypedDict):
    """Describe one board download for a voice in `voices.json`.

    Use `firmware()` to match the file and its checksum to the voice
    before publishing it. The board selects the download label, and
    `bytes` lists the measured size of each memory section.
    """

    board: str
    file: str
    sha256: str
    bytes: dict[str, int]


def firmware(voice: Voice, board: str, directory: Path) -> tuple[Path, Image]:
    """Match the firmware record to the preset and the compiled file."""
    expected = voice.image_info(board)
    path = directory / board / voice.image_name(board)
    record = json.loads(path.with_suffix(".json").read_text(encoding="utf-8"))
    expected["sha256"] = hashlib.sha256(path.read_bytes()).hexdigest()
    if any(record.get(k) != v for k, v in expected.items()):
        raise ValueError(f"{path} does not match its firmware record")
    return path, Image(
        board=board, file=path.name, sha256=record["sha256"], bytes=record["bytes"]
    )


def assemble(renderer: Path, firmware_dir: Path, site: Path) -> None:
    """Replace the site only after all previews and downloads are ready."""
    voices = catalogue()
    compiled = json.loads(subprocess.check_output([renderer, "voices"]))
    if compiled != [voice.preset() for voice in voices]:
        raise ValueError("voice settings changed, rebuild audio_example_renderer")
    examples = demos()
    compiled = json.loads(subprocess.check_output([renderer, "demos"]))
    if compiled != [demo.preset() for demo in examples]:
        raise ValueError("demo settings changed, rebuild audio_example_renderer")
    # A failed build must not mix old downloads with new previews.
    with tempfile.TemporaryDirectory(dir=site.parent) as tmp:
        staging = Path(tmp) / "site"
        shutil.copytree(ROOT / "docs", staging, ignore=shutil.ignore_patterns("*.md"))
        write_catalogue(voices, renderer, firmware_dir, staging)
        write_demos(examples, renderer, staging)
        if site.exists():
            site.rename(Path(tmp) / "previous")
        staging.rename(site)


def write_demos(examples: list[Demo], renderer: Path, site: Path) -> None:
    """Play one effect at a time without adding any firmware downloads."""
    directory = site / "audio/effects"
    directory.mkdir()
    for demo in examples:
        subprocess.run(
            [
                renderer,
                "demo",
                demo.id,
                site / "audio/source.wav",
                directory / f"{demo.id}.wav",
            ],
            check=True,
        )
    shutil.copyfile(DEMOS, site / "effects.json")
    html = TEMPLATES.get_template("effects.html").render(demos=examples)
    (site / "effects.html").write_text(html, encoding="utf-8")


def write_catalogue(
    voices: list[Voice], renderer: Path, firmware_dir: Path, site: Path
) -> None:
    """Write the previews, firmware, checksums and catalogue into a staged site."""
    (site / "firmware").mkdir()
    sums = []
    entries = []
    for voice in [*voices, PASSTHROUGH]:
        images = []
        for board in BOARDS:
            path, image = firmware(voice, board, firmware_dir)
            shutil.copyfile(path, site / "firmware" / path.name)
            images.append(image)
            sums.append(f"{image['sha256']}  firmware/{path.name}")
        preview = "audio/source.wav"
        if voice != PASSTHROUGH:
            preview = f"audio/{voice.stem}.wav"
            subprocess.run(
                [
                    renderer,
                    "voice",
                    voice.id,
                    site / "audio/source.wav",
                    site / preview,
                ],
                check=True,
            )
        entries.append(
            {
                "id": voice.id,
                "name": voice.name,
                "revision": voice.revision,
                "description": voice.description,
                "preview": preview,
                "engine": voice.engine_tag,
                "engineVersion": voice.engine_version,
                "parameters": voice.engine.model_dump(mode="json", by_alias=True),
                "images": images,
            }
        )

    # A cached player must never apply a different catalogue's voice order.
    module = site / "voices.wasm"
    build_wasm(voices, module)
    digest = hashlib.sha256(module.read_bytes()).hexdigest()[:16]
    module = module.rename(site / f"voices-{digest}.wasm")

    # Play the original first for comparison. Keep the published JSON in catalogue order.
    listening_order = sorted(entries, key=lambda entry: entry["id"] != PASSTHROUGH.id)
    html = TEMPLATES.get_template("index.html").render(
        voices=listening_order, boards=BOARDS, wasm=module.name
    )
    (site / "index.html").write_text(html, encoding="utf-8")
    catalogue_data = {
        "schema": 1,
        "source": "audio/source.wav",
        "credits": "https://github.com/maxmakesmagic/voicechanger/blob/main/docs/audio/README.md",
        "voices": entries,
    }
    (site / "voices.json").write_text(
        json.dumps(catalogue_data, indent=2) + "\n", encoding="utf-8"
    )
    (site / "SHA256SUMS").write_text("\n".join(sums) + "\n", encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("renderer", type=Path)
    args = parser.parse_args()
    assemble(args.renderer.resolve(), ROOT / "build/firmware", ROOT / "build/site")
