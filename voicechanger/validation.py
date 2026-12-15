"""Common rules for voice manifests and generated C++ values."""

import struct
from typing import Annotated, Union

from pydantic import BaseModel, ConfigDict, Field, JsonValue
from pydantic.alias_generators import to_camel


class ManifestModel(BaseModel):
    """Share the file format rules across voices, engines and effects.

    Define Python fields in snake case. The model reads their camel case
    names from JSON, so `ring_hz` becomes `ringHz`. Use `model_validate`
    to read a settings object and `model_dump(mode="json", by_alias=True)`
    to write the same field names back. Unknown fields and nonfinite
    numbers are errors. Validated settings are read-only.
    """

    model_config = ConfigDict(
        alias_generator=to_camel,
        extra="forbid",
        strict=True,
        frozen=True,
        allow_inf_nan=False,
    )


def _numeric_limits(schema: dict[str, JsonValue]) -> None:
    # Pydantic uses its Python constraint names for bounds on unions.
    for key, keyword in (
        ("ge", "minimum"),
        ("le", "maximum"),
        ("gt", "exclusiveMinimum"),
    ):
        if key in schema:
            schema[keyword] = schema.pop(key)


# Preserve the original JSON number in the catalogue and firmware records.
Number = Annotated[Union[int, float], Field(json_schema_extra=_numeric_limits)]


def float32(value: float) -> float:
    """Round a value to the precision used by the audio processors."""
    return struct.unpack("f", struct.pack("f", value))[0]


def arguments(*values: float) -> str:
    """Emit a C++ aggregate at the precision the board uses."""
    return "{" + ", ".join(f"{float32(value)}f" for value in values) + "}"
