"""Compile the catalogue voices for in-browser recording playback."""

from __future__ import annotations

import os
import subprocess
import tempfile
from pathlib import Path

from jinja2 import Environment, FileSystemLoader, StrictUndefined

from . import ROOT
from .presets import Voice, generate_tables


def _zig(compiler: str, *args: str | Path) -> None:
    """Keep the pinned compiler in a separate environment from the CMake tools."""
    subprocess.run(
        [
            "uv",
            "run",
            "--locked",
            "--no-active",
            "--only-group",
            "wasm",
            "python",
            "-m",
            "ziglang",
            compiler,
            "-target",
            "wasm32-wasi",
            "-O3",
            *args,
        ],
        env={**os.environ, "UV_PROJECT_ENVIRONMENT": str(ROOT / "build/zig")},
        cwd=ROOT,
        check=True,
    )


def build_wasm(voices: list[Voice], output: Path) -> None:
    """Build one module with a processor for each voice in catalogue order.

    The browser passes the original audio through unchanged for passthrough.
    It selects each other voice with reset(index) before it processes a take.
    Only the catalogue build needs Zig and its WebAssembly toolchain.
    """
    templates = Environment(
        loader=FileSystemLoader(Path(__file__).parent / "templates"),
        undefined=StrictUndefined,
        trim_blocks=True,
    )
    sources = {path for voice in voices for path in voice.engine.sources()}
    headers = sorted(path.name for path in sources if path.suffix == ".h")
    processors = sorted(path for path in sources if path.suffix == ".cpp")
    source = templates.get_template("voices.cpp").render(voices=voices, headers=headers)
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        generate_tables(voices, work)
        entry = work / "voices.cpp"
        entry.write_text(source, encoding="utf-8")
        # Compile with the C++ headers, then link only the C runtime. No
        # filesystem or other WASI imports are available in the browser.
        objects = []
        for cpp in (entry, ROOT / "tests/support/cmsis_fft_stub.cpp", *processors):
            obj = work / (cpp.stem + ".o")
            _zig(
                "c++",
                "-std=c++17",
                "-DNDEBUG",
                "-fno-rtti",
                "-fno-exceptions",
                "-fno-threadsafe-statics",
                "-fno-math-errno",
                "-ffp-contract=off",
                f"-I{work}",
                "-Itests/support",
                "-Isrc",
                "-Itools",
                "-Ilibraries/VoiceChangerCommon/src",
                "-c",
                cpp,
                "-o",
                obj,
            )
            objects.append(obj)
        _zig(
            "cc",
            "-mexec-model=reactor",
            "-Wl,--export-memory,--strip-all,--export=reset,--export=process",
            "-Wl,--export=channels,--export=trim,--export=tail,--export=sustains",
            *objects,
            "-o",
            output.resolve(),
        )
