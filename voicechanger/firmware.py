"""Build offline Teensy firmware for one board, one preset at a time."""

import argparse
import hashlib
import json
import shutil
import subprocess
import sys
from pathlib import Path

from . import ROOT
from .presets import PASSTHROUGH, Voice, catalogue


def stage_sketch(sketch: Path, voice: Voice) -> None:
    """Prepare an Arduino sketch that selects one voice at compile time."""
    sketch.mkdir(parents=True, exist_ok=True)
    stock = ROOT / "stock"
    shutil.copyfile(stock / "firmware/firmware.ino", sketch / "stock.ino")
    for header in ("VoiceControl.h", "StockVoice.h"):
        shutil.copyfile(stock / header, sketch / header)
    if voice.engine == "passthrough":
        headers = ["PassThrough.h"]
    elif voice.engine == "metallic":
        headers = ["Metallic.h"]
    elif voice.engine == "pipeline":
        headers = [
            "VoiceEffects.h",
            "VoicePipeline.h",
            "Metallic.h",
            "SpectralVoices.h",
        ]
        shutil.copyfile(stock / "SpeechAnalysis.h", sketch / "SpeechAnalysis.h")
    else:
        headers = ["SpectralVoices.h"]
    for header in headers:
        if header == "SpectralVoices.h":
            for file in (header, "VocoderProcessor.h"):
                shutil.copyfile(ROOT / "vocoder" / file, sketch / file)
        else:
            shutil.copyfile(stock / header, sketch / header)
    includes = "".join(f'#include "{header}"\n' for header in headers)
    (sketch / "SelectedVoice.h").write_text(
        f"{includes}"
        f'constexpr char voiceName[] = "{voice.stem}";\n'
        f"auto engine = {voice.expression};\n",
        encoding="utf-8",
    )


def build(fqbn: str, selected: list[Voice]) -> None:
    """Compile each voice and record its firmware checksum and memory use."""
    board = fqbn.split(":")[2]
    work = ROOT / "build/stock" / board
    output = ROOT / "build/firmware" / board
    output.mkdir(parents=True, exist_ok=True)
    sketch = work / "stock"
    objects = work / "objects"

    properties = subprocess.check_output(
        [
            "arduino-cli",
            "board",
            "details",
            "--fqbn",
            fqbn,
            "--show-properties=expanded",
        ],
        text=True,
    )
    props = dict(row.split("=", 1) for row in properties.splitlines() if "=" in row)
    size_tool = Path(props["runtime.tools.teensy-tools.path"]) / "teensy_size"
    for voice in selected:
        metadata = voice.image_info(board)
        filename = voice.image_name(board)
        print(
            f"Building {filename} ({voice.engine} v{voice.engine_version})", flush=True
        )
        stage_sketch(sketch, voice)
        subprocess.run(
            [
                "arduino-cli",
                "compile",
                "--fqbn",
                fqbn,
                "--warnings",
                "all",
                "--library",
                ROOT / "libraries/VoiceChangerCommon",
                "--output-dir",
                objects,
                sketch,
            ],
            check=True,
        )
        elf = objects / "stock.ino.elf"
        subprocess.run(
            [
                sys.executable,
                ROOT / "ci/check-arduino-size.py",
                "--budgets",
                ROOT / "ci/arduino-size-budgets.json",
                "--board",
                fqbn,
                "--sketch",
                f"stock-{voice.engine}",
                "--elf",
                elf,
                "--teensy-size",
                size_tool,
            ],
            check=True,
        )
        image = (objects / "stock.ino.hex").read_bytes()
        (output / filename).write_bytes(image)
        report = json.loads(subprocess.check_output([size_tool, "--json", elf]))
        metadata["sha256"] = hashlib.sha256(image).hexdigest()
        metadata["bytes"] = {s["name"]: s["size"] for s in report["sections"]}
        (output / filename).with_suffix(".json").write_text(
            json.dumps(metadata, indent=2) + "\n", encoding="utf-8"
        )


def main() -> None:
    """Build one voice or all voices for the requested board."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", choices=("teensy40", "teensy41"))
    voices = [*catalogue(), PASSTHROUGH]
    parser.add_argument("--voice", choices=[v.id for v in voices])
    args = parser.parse_args()
    fqbn = f"teensy:avr:{args.board}:usb=serial,speed=600,opt=o2std,keys=en-us"
    build(fqbn, [v for v in voices if args.voice in (None, v.id)])


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(str(error))
