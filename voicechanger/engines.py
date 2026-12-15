"""Validate the settings for processors used alone or in a pipeline."""

import struct

SPECTRAL = {
    "choir": "Choir",
    "wraith": "Wraith",
    "swarm": "Swarm",
    "haunting": "Haunting",
    "oracle": "Oracle",
}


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


def engine_initializer(engine: str, params: dict[str, object]) -> str:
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
