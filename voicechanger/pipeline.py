"""Validate a layered voice and emit its C++ constructors."""

from .engines import SPECTRAL, engine_initializer, fields, number

_TRIGGERS = {"speech.start": "Start", "speech.end": "End", "speech.onset": "Onset"}
_BURSTS = {"shutdown": ("Shutdown", 10, 1000), "spark": ("Spark", 5, 250)}


def _stage(effect: str, params: dict[str, object], first: bool) -> str:
    if effect == "ring_modulator":
        fields(params, "frequencyHz")
        hz = number(params["frequencyHz"], 1, 5000)
        return f"voicechanger::RingMod{{{hz}f}}"
    if effect == "resonance":
        fields(params, "delaySamples", "feedback")
        delay = params["delaySamples"]
        if type(delay) is not int or not 1 <= delay <= 256:
            raise ValueError("delaySamples must be an integer from 1 to 256")
        feedback = number(params["feedback"], -0.95, 0.95)
        return f"voicechanger::Resonance{{{delay}, {feedback}f}}"

    # A source would discard the output of any earlier stages.
    if not first:
        raise ValueError("only ring_modulator and resonance can follow the first stage")
    if effect == "dry":
        if params:
            raise ValueError("dry accepts no parameters")
        return "voicechanger::Dry{}"
    if effect == "servo":
        fields(params, "minHz", "maxHz")
        low = number(params["minHz"], 40, 4000)
        high = number(params["maxHz"], 40, 4000)
        if low > high:
            raise ValueError("minHz must not exceed maxHz")
        return f"voicechanger::Servo{{{low}f, {high}f}}"
    if effect in _BURSTS:
        fields(params, "durationMs", "trigger")
        name, low_ms, high_ms = _BURSTS[effect]
        duration = number(params["durationMs"], low_ms, high_ms)
        trigger = params["trigger"]
        if not isinstance(trigger, str) or trigger not in _TRIGGERS:
            raise ValueError(f"trigger must be one of {', '.join(_TRIGGERS)}")
        event = _TRIGGERS[trigger]
        return f"voicechanger::{name}{{{duration}f, voicechanger::Trigger::{event}}}"
    if effect == "harmonic":
        fields(params, "ratio")
        ratio = number(params["ratio"], 0.25, 4)
        return f"voicechanger::Harmonic{{{ratio}f}}"
    if effect == "metallic" or effect in SPECTRAL:
        return f"voicechanger::EngineStage{{{engine_initializer(effect, params)}}}"
    raise ValueError(f"unknown effect {effect!r}")


def pipeline_initializer(params: dict[str, object]) -> str:
    """Check layer order, settings and resource limits before emitting a pipeline."""
    fields(params, "layers")
    layers = params["layers"]
    if not isinstance(layers, list) or not 1 <= len(layers) <= 6:
        raise ValueError("layers must be an array of 1 to 6 layers")

    expressions = []
    total_stages = 0
    has_spectral = False
    for i, layer in enumerate(layers):
        path = f"layers[{i}]"
        try:
            fields(layer, "gain", "stages")
            path = f"layers[{i}].gain"
            gain = number(layer["gain"], 0, 2)
            path = f"layers[{i}].stages"
            stages = layer["stages"]
            if not isinstance(stages, list) or not 1 <= len(stages) <= 4:
                raise ValueError("expected an array of 1 to 4 stages")
            total_stages += len(stages)
            if total_stages > 10:
                raise ValueError("a pipeline can have at most 10 stages")

            chain = []
            for j, stage in enumerate(stages):
                path = f"layers[{i}].stages[{j}]"
                settings = stage.copy() if isinstance(stage, dict) else {}
                effect = settings.pop("effect", None)
                if not isinstance(effect, str) or not effect:
                    raise ValueError("expected an object with an effect name")
                if effect in SPECTRAL:
                    if has_spectral:
                        raise ValueError("a pipeline can have only one spectral engine")
                    has_spectral = True
                chain.append(_stage(effect, settings, first=j == 0))
            # Validate muted layers too, but omit their processing and delay.
            if gain > 0:
                expressions.append(
                    f"voicechanger::Layer{{{gain}f, {', '.join(chain)}}}"
                )
        except ValueError as error:
            raise ValueError(f"{path}: {error}") from error
    if not expressions:
        raise ValueError("at least one layer must have nonzero gain")
    return "voicechanger::VoicePipeline{" + ", ".join(expressions) + "}"
