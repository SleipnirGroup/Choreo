#!/usr/bin/env python

"""
Runs clang-tidy via ctcache on the C++ sources and headers in the current
directory. ctcache skips files whose preprocessed source, clang-tidy config,
and arguments match a previous clean run. Cache entries the run didn't use are
deleted.
"""

import argparse
import json
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

# Files clang-tidy doesn't check, relative to the current directory.
# trajoptlib's rust_ffi.hpp is part of the Rust build, which provides rust/cxx.h
EXCLUDED_FILES = {Path("src/rust_ffi.hpp")}


def write_compile_commands(
    compile_commands_filename: Path, filenames: list[Path], output_dir: Path
) -> list[Path]:
    """
    Writes a compile_commands.json with entries for headers too, and returns the
    files that have a compile command.

    Each header gets the command of the closest source file whose directory or
    include paths contain the header.
    """
    with open(compile_commands_filename) as f:
        compile_commands = json.load(f)

    # Maps each source file to its compile command
    sources: dict[Path, dict[str, str]] = {}

    # Maps each source file to the directories it includes headers from
    include_dirs: dict[Path, list[Path]] = {}

    for entry in compile_commands:
        directory = Path(entry["directory"])
        source = directory / entry["file"]
        if source not in sources:
            sources[source] = entry
            include_dirs[source] = [
                source.parent,
                *(
                    directory / d
                    for d in re.findall(r"(?:-I|-isystem) ?(\S+)", entry["command"])
                ),
            ]

    analyzable_files = []
    for filename in filenames:
        path = filename.resolve()
        if path in sources:
            analyzable_files.append(filename)
        elif path.suffix == ".hpp":
            candidates = [
                source
                for source, dirs in include_dirs.items()
                if any(path.is_relative_to(d) for d in dirs)
            ]
            if not candidates:
                continue
            source = max(candidates, key=lambda s: len(os.path.commonpath([path, s])))
            entry = sources[source]

            # Compile the header in place of the source file
            compile_commands.append(
                {
                    "directory": entry["directory"],
                    "file": str(path),
                    "command": entry["command"].replace(
                        entry["file"], f"-x c++-header {path}"
                    ),
                }
            )
            analyzable_files.append(filename)

    with open(output_dir / "compile_commands.json", "w") as f:
        json.dump(compile_commands, f)

    return analyzable_files


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "-p",
        dest="build_dir",
        type=Path,
        default=Path("build"),
        help="directory containing compile_commands.json",
    )
    parser.add_argument(
        "-j",
        dest="jobs",
        type=int,
        default=os.cpu_count(),
        help="number of clang-tidy processes to run in parallel",
    )
    parser.add_argument(
        "--extra-arg",
        action="append",
        default=[],
        help="extra compiler argument for clang-tidy (repeatable)",
    )
    args = parser.parse_args()

    filenames = [
        Path(f)
        for f in subprocess.check_output(
            ["git", "ls-files", "*.cpp", "*.hpp"], encoding="utf-8"
        ).split()
        if Path(f) not in EXCLUDED_FILES
    ]

    # ctcache hashes the clang-tidy arguments, so the compile commands go in a
    # fixed directory
    compile_commands_dir = args.build_dir / "clang-tidy"
    compile_commands_dir.mkdir(exist_ok=True)

    # Headers get the compile command of a nearby source file
    filenames = write_compile_commands(
        args.build_dir / "compile_commands.json", filenames, compile_commands_dir
    )

    command = [
        "clang-tidy-cache",
        "clang-tidy",
        "--quiet",
        "-p",
        compile_commands_dir,
        *(f"--extra-arg={arg}" for arg in args.extra_arg),
    ]

    def run(filename: Path) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [*command, filename],
            check=False,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            encoding="utf-8",
        )

    # ctcache sets an entry's mtime when it stores or hits the entry
    run_start = (compile_commands_dir / "compile_commands.json").stat().st_mtime

    with ThreadPoolExecutor(args.jobs) as executor:
        results = list(executor.map(run, filenames))

    # Delete cache entries last stored or hit before this run
    if cache_dir := os.environ.get("CTCACHE_DIR"):
        for entry in Path(cache_dir).glob("*/*"):
            if entry.stat().st_mtime < run_start:
                entry.unlink()

    success = True
    for filename, result in zip(filenames, results):
        if result.returncode != 0 or result.stdout:
            print(f"== clang-tidy {filename} ==\n{result.stdout}", end="")
            success = False

    sys.exit(0 if success else 1)


if __name__ == "__main__":
    main()
