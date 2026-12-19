"""Generate a reviewable, static launch profile for a Canis runtime."""

import json
import os
import re
from pathlib import Path

import yaml


def initialize(runtime: Path, output: Path, executable: str | None = None):
    runtime = runtime.resolve(strict=True)
    output = output.parent.resolve() / output.name
    settings = runtime / "project_settings/project.canis"
    assets = runtime / "assets"
    if output.is_relative_to(runtime):
        raise ValueError("Keep the profile outside the runtime")
    if not assets.is_dir() or assets.is_symlink():
        raise ValueError("Expected an assets directory inside the runtime")
    if executable is None:
        if not settings.resolve().is_relative_to(runtime):
            raise ValueError("Project settings must be inside the runtime")
        config = yaml.safe_load(settings.read_text(encoding="utf-8"))
        if (
            not isinstance(config, dict)
            or not isinstance(config.get("executableName"), (str, int))
            or isinstance(config["executableName"], bool)
        ):
            raise ValueError("Missing executableName in project.canis")
        executable = str(config["executableName"])
    if executable in (".", "..") or not re.fullmatch(r"[a-zA-Z0-9_.+-]+", executable):
        raise ValueError("Expected a Canis executable name without a path")

    scenes = {}
    for path in sorted(assets.rglob("*.scene")):
        if (
            path.suffix == ".scene"
            and path.is_file()
            and not path.is_symlink()
            and path.resolve().is_relative_to(assets)
        ):
            alias = path.relative_to(assets).with_suffix("").as_posix()
            scenes[alias] = path.relative_to(runtime).as_posix()
    if not scenes:
        raise ValueError("No .scene files found under assets")

    def relative(path):
        return Path(os.path.relpath(path, output.parent)).as_posix()

    profile = {
        "runtime": relative(runtime),
        "executable": executable,
        "scenes": scenes,
        "readers": {},
        "artifacts": relative(runtime.parent / "build/mcp-runs"),
    }
    with output.open("x", encoding="utf-8") as stream:
        json.dump(profile, stream, indent=2)
        stream.write("\n")
