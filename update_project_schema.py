#!/usr/bin/env python

"""Update the shared project-version constants.

Schema changes also require updating the JSON schema, generated types, and
version-specific application code.
"""

from collections.abc import Callable
from dataclasses import dataclass
from pathlib import Path


@dataclass(frozen=True, slots=True)
class Location:
    relative_path: Path
    template: Callable[[int], str]


LOCATIONS: list[Location] = [
    Location(
        relative_path=Path("document", "ts", "src", "ProjectSchemaVersion.ts"),
        template=lambda version: f"export const PROJECT_SCHEMA_VERSION = {version};",
    ),
    Location(
        relative_path=Path(
            "document", "cpp", "include", "choreo", "document", "project_schema_version.hpp"
        ),
        template=lambda version: f"""// Copyright (c) Choreo contributors

#pragma once

#include <cstdint>

namespace choreo::document {{

inline constexpr std::uint32_t kProjectSchemaVersion = {version};

}}""",
    ),
]


def update_version(version: int) -> None:
    if not 0 <= version <= 0xFFFFFFFF:
        raise ValueError("Project schema version must fit in an unsigned 32-bit integer")

    for location in LOCATIONS:
        file_path = Path(__file__).parent / location.relative_path
        file_path.write_text(
            location.template(version) + "\n", encoding="utf-8", newline="\n"
        )


if __name__ == "__main__":
    import argparse

    parser = argparse.ArgumentParser(
        description="Update shared project schema version constants",
        epilog="Update the schema, generated types, and version-specific application code separately.",
    )
    parser.add_argument("version", type=int, help="Project schema version")
    args = parser.parse_args()
    try:
        update_version(args.version)
    except ValueError as error:
        parser.error(str(error))
