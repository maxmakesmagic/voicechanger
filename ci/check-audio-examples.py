#!/usr/bin/env python3

"""Regenerate the audio examples and check them against committed WAV files."""

import argparse
import math
import subprocess
import sys
import tempfile
import wave
from array import array
from pathlib import Path

MAX_ABSOLUTE_DELTA = 4
MAX_RMS_DELTA = 1.0

EXAMPLES = (
    ("pitch-up-1.25.wav", ("pitch", "--ratio", "1.25")),
    ("pitch-down-0.80.wav", ("pitch", "--ratio", "0.80")),
    (
        "chorus.wav",
        (
            "chorus",
            "--delay-ms",
            "18",
            "--depth-ms",
            "8",
            "--rate-hz",
            "0.8",
            "--wet",
            "0.6",
        ),
    ),
    (
        "vocoder.wav",
        (
            "vocoder",
            "--carrier-hz",
            "110",
            "--attack-ms",
            "2",
            "--release-ms",
            "35",
            "--noise-mix",
            "0.25",
            "--gate-dbfs",
            "-60",
        ),
    ),
)


class AudioExampleCheckError(Exception):
    """An example cannot be regenerated or compared."""


def parse_args() -> argparse.Namespace:
    """Read the paths to the renderer and the example recordings."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--renderer",
        required=True,
        type=Path,
        help="path to the audio_example_renderer executable",
    )
    parser.add_argument(
        "--audio-dir",
        required=True,
        type=Path,
        help="directory containing source.wav and the committed examples",
    )
    return parser.parse_args()


def run_renderer(
    renderer: Path, source: Path, output: Path, arguments: tuple[str, ...]
) -> None:
    """Render one example and require an output file."""
    command = [str(renderer), *arguments, str(source), str(output)]
    try:
        result = subprocess.run(
            command,
            check=False,
            capture_output=True,
            text=True,
        )
    except OSError as error:
        raise AudioExampleCheckError(
            f"cannot run renderer {renderer}: {error}"
        ) from error

    if result.returncode != 0:
        diagnostics = []
        if result.stdout.strip():
            diagnostics.append(f"stdout: {result.stdout.strip()}")
        if result.stderr.strip():
            diagnostics.append(f"stderr: {result.stderr.strip()}")
        detail = "; ".join(diagnostics) or "no diagnostic output"
        raise AudioExampleCheckError(
            f"renderer exited with status {result.returncode}: {detail}"
        )
    if not output.is_file():
        raise AudioExampleCheckError(
            f"renderer succeeded but did not create {output.name}"
        )


def read_wav(path: Path):
    """Return the WAV metadata and signed 16-bit samples in native byte order."""
    try:
        with wave.open(str(path), "rb") as wav_file:
            parameters = wav_file.getparams()
            pcm_bytes = wav_file.readframes(parameters.nframes)
    except (OSError, EOFError, wave.Error) as error:
        raise AudioExampleCheckError(f"cannot read WAV file {path}: {error}") from error

    if parameters.comptype != "NONE":
        raise AudioExampleCheckError(
            f"{path} is compressed ({parameters.comptype}), expected PCM"
        )
    if parameters.sampwidth != 2:
        raise AudioExampleCheckError(
            f"{path} uses {parameters.sampwidth * 8}-bit samples, expected PCM16"
        )
    expected_bytes = parameters.nframes * parameters.nchannels * parameters.sampwidth
    if len(pcm_bytes) != expected_bytes:
        raise AudioExampleCheckError(
            f"{path} contains {len(pcm_bytes)} PCM bytes, expected {expected_bytes}"
        )

    samples = array("h")
    samples.frombytes(pcm_bytes)
    if sys.byteorder != "little":
        samples.byteswap()
    return parameters, samples


def format_metadata(parameters) -> str:
    """Describe the frame count, channels, sample rate and bit depth."""
    channels = parameters.nchannels
    channel_label = {1: "mono", 2: "stereo"}.get(channels, f"{channels} channels")
    return (
        f"{parameters.nframes} frames, {channel_label}, "
        f"{parameters.framerate} Hz, PCM{parameters.sampwidth * 8}"
    )


def compare_wavs(committed_path: Path, regenerated_path: Path) -> str:
    """Require matching metadata and bound both peak and RMS sample errors."""
    committed_parameters, committed_samples = read_wav(committed_path)
    regenerated_parameters, regenerated_samples = read_wav(regenerated_path)

    if regenerated_parameters != committed_parameters:
        raise AudioExampleCheckError(
            "WAV metadata differs: "
            f"committed=({format_metadata(committed_parameters)}; "
            f"compression={committed_parameters.comptype!r}/"
            f"{committed_parameters.compname!r}), "
            f"regenerated=({format_metadata(regenerated_parameters)}; "
            f"compression={regenerated_parameters.comptype!r}/"
            f"{regenerated_parameters.compname!r})"
        )
    if len(regenerated_samples) != len(committed_samples):
        raise AudioExampleCheckError(
            "decoded sample counts differ despite matching WAV metadata"
        )
    if not committed_samples:
        raise AudioExampleCheckError("WAV contains no PCM samples")

    maximum_delta = 0
    squared_delta_sum = 0
    for committed, regenerated in zip(committed_samples, regenerated_samples):
        delta = regenerated - committed
        maximum_delta = max(maximum_delta, abs(delta))
        squared_delta_sum += delta * delta
    rms_delta = math.sqrt(squared_delta_sum / len(committed_samples))

    summary = (
        f"{format_metadata(committed_parameters)}; "
        f"max |delta|={maximum_delta}, RMS delta={rms_delta:.6f}"
    )
    failures = []
    if maximum_delta > MAX_ABSOLUTE_DELTA:
        failures.append(
            f"maximum absolute PCM delta {maximum_delta} exceeds {MAX_ABSOLUTE_DELTA}"
        )
    if rms_delta > MAX_RMS_DELTA:
        failures.append(f"RMS PCM delta {rms_delta:.6f} exceeds {MAX_RMS_DELTA:.1f}")
    if failures:
        raise AudioExampleCheckError(f"{'; '.join(failures)} ({summary})")
    return summary


def validate_inputs(renderer: Path, audio_dir: Path) -> Path:
    """Return the source recording once the renderer and all examples exist."""
    if not renderer.is_file():
        raise AudioExampleCheckError(f"renderer does not exist: {renderer}")
    if not audio_dir.is_dir():
        raise AudioExampleCheckError(f"audio directory does not exist: {audio_dir}")

    source = audio_dir / "source.wav"
    if not source.is_file():
        raise AudioExampleCheckError(f"source WAV does not exist: {source}")

    missing_examples = [
        name for name, _ in EXAMPLES if not (audio_dir / name).is_file()
    ]
    if missing_examples:
        raise AudioExampleCheckError(
            "committed example WAVs do not exist: " + ", ".join(missing_examples)
        )
    return source


def main() -> int:
    """Compare all examples and report each failure before exiting."""
    args = parse_args()
    renderer = args.renderer.resolve()
    audio_dir = args.audio_dir.resolve()

    try:
        source = validate_inputs(renderer, audio_dir)
    except AudioExampleCheckError as error:
        print(f"Audio example check failed: {error}", file=sys.stderr)
        return 1

    failures = []
    with tempfile.TemporaryDirectory(prefix="voicechanger-audio-examples-") as temp:
        temp_dir = Path(temp)
        for filename, renderer_arguments in EXAMPLES:
            regenerated = temp_dir / filename
            try:
                run_renderer(
                    renderer,
                    source,
                    regenerated,
                    renderer_arguments,
                )
                summary = compare_wavs(audio_dir / filename, regenerated)
            except AudioExampleCheckError as error:
                failures.append(f"{filename}: {error}")
                print(f"FAIL {filename}: {error}", file=sys.stderr)
            else:
                print(f"PASS {filename}: {summary}")

    if failures:
        print(
            f"Audio example check failed: {len(failures)} of "
            f"{len(EXAMPLES)} files did not match.",
            file=sys.stderr,
        )
        return 1

    print(
        f"Audio example check passed: {len(EXAMPLES)} files match within "
        f"max |delta| <= {MAX_ABSOLUTE_DELTA} and "
        f"RMS delta <= {MAX_RMS_DELTA:.1f}."
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
