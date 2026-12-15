"""Create or validate stock voice presets without compiling firmware."""

import argparse
import json
from pathlib import Path

from . import ROOT
from .presets import catalogue


def parameters(settings: list[str]) -> dict[str, object]:
    """Read numeric values and arrays in the same format as voice.json."""
    result = {}
    for setting in settings:
        key, separator, value = setting.partition("=")
        if not key or not separator:
            raise ValueError(f"expected PARAMETER=VALUE, got {setting!r}")
        if key in result:
            raise ValueError(f"duplicate parameter {key!r}")
        try:
            result[key] = json.loads(value)
        except json.JSONDecodeError as error:
            raise ValueError(f"invalid JSON value for {key!r}") from error
    return result


def main(directory: Path = ROOT / "voices") -> None:
    """List validated presets or create a variation of one of them."""
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("check", help="validate and list all presets")
    new = commands.add_parser("new", help="copy a preset with optional changes")
    new.add_argument("id")
    new.add_argument("--from", dest="source", required=True, metavar="ID")
    new.add_argument("--name")
    new.add_argument("--description")
    new.add_argument("--set", action="append", default=[], metavar="PARAMETER=VALUE")
    args = parser.parse_args()
    try:
        voices = {v.id: v for v in catalogue(directory)}
        if args.command == "check":
            for voice in voices.values():
                print(f"{voice.id} r{voice.revision} ({voice.engine})")
            return
        if args.source not in voices:
            parser.error(f"unknown source preset {args.source!r}")
        source = voices[args.source]
        path = source.create_variant(
            directory,
            args.id,
            args.name if args.name is not None else args.id.replace("-", " ").title(),
            args.description if args.description is not None else source.description,
            parameters(args.set),
        )
        print(path)
    except (OSError, ValueError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
