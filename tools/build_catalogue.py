#!/usr/bin/env python3
"""Assemble the playable site from the renderer and both boards' firmware."""

import argparse
import hashlib
import json
import shutil
import subprocess
import tempfile
from html import escape
from pathlib import Path
from string import Template
from typing import TypedDict

from voices import PASSTHROUGH, ROOT, Voice, catalogue

BOARDS = {"teensy40": "Teensy 4.0", "teensy41": "Teensy 4.1"}


class Image(TypedDict):
    """Details of one firmware download in the public catalogue."""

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


def row(voice: Voice, preview: str, images: list[Image]) -> str:
    """Render the audio player and board links for one voice."""
    label = escape(voice.name)
    links = " ".join(
        f'<a download href="firmware/{image["file"]}" '
        f'aria-label="{label} for {BOARDS[image["board"]]}">{BOARDS[image["board"]]}</a>'
        for image in images
    )
    return f"""      <section id="{voice.id}">
        <div><h2>{label}</h2><p>{escape(voice.description)}</p></div>
        <div class="downloads">{links}</div>
        <audio controls preload="metadata" aria-label="{label}" src="{preview}">
          <a href="{preview}">{label} WAV</a>
        </audio>
      </section>"""


def assemble(renderer: Path, firmware_dir: Path, site: Path) -> None:
    """Replace the site only after all previews and downloads are ready."""
    voices = catalogue()
    compiled = json.loads(subprocess.check_output([renderer, "voices"]))
    if compiled != [voice.preset() for voice in voices]:
        raise ValueError("voice settings changed, rebuild audio_example_renderer")
    # A failed build must not mix old downloads with new previews.
    with tempfile.TemporaryDirectory(dir=site.parent) as tmp:
        staging = Path(tmp) / "site"
        shutil.copytree(ROOT / "docs", staging)
        write_catalogue(voices, renderer, firmware_dir, staging)
        if site.exists():
            site.rename(Path(tmp) / "previous")
        staging.rename(site)


def write_catalogue(
    voices: list[Voice], renderer: Path, firmware_dir: Path, site: Path
) -> None:
    """Write the previews, firmware, checksums and catalogue into a staged site."""
    (site / "firmware").mkdir()
    rows = []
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
        rows.append(row(voice, preview, images))
        entries.append(
            {
                "id": voice.id,
                "name": voice.name,
                "revision": voice.revision,
                "description": voice.description,
                "preview": preview,
                "engine": voice.engine,
                "engineVersion": voice.engine_version,
                "parameters": voice.parameters,
                "hardwareTested": False,
                "images": images,
            }
        )

    index = site / "index.html"
    heading = "<h1>Voicechanger</h1>"
    home = index.read_text(encoding="utf-8")
    if home.count(heading) != 1:
        raise ValueError("missing Voicechanger heading in docs/index.html")
    link = '<nav><a href="voices.html">Stock voices and firmware</a></nav>'
    index.write_text(home.replace(heading, heading + "\n    " + link), encoding="utf-8")
    template = Template(
        Path(__file__).with_name("voices.html").read_text(encoding="utf-8")
    )
    (site / "voices.html").write_text(
        template.substitute(rows="\n".join(rows)), encoding="utf-8"
    )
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
