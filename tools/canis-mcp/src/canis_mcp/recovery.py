"""Offline restoration of the last interrupted scene and terrain save."""

import filecmp
import json
import os
import shutil
import tempfile
from pathlib import Path
from uuid import uuid4

from canis_mcp.editor import Editors


def restore(runtime: Path, apply=False):
    runtime = runtime.resolve()
    if Editors(runtime, {}).discover():
        raise RuntimeError("Close the editor before recovery")
    root = runtime / "user_settings/mcp/recovery"
    if root.resolve() != root or any(p.is_symlink() for p in root.iterdir()):
        raise ValueError("Unsafe recovery path")
    # Check and restore can run in the same process. Equal file sizes and
    # timestamps do not imply equal bytes after a subsequent manual edit.
    filecmp.clear_cache()
    journal = json.loads((root / "journal.json").read_bytes())
    if not isinstance(journal, list) or not 1 <= len(journal) <= 33:
        raise ValueError("Invalid journal")
    targets = {}
    for index, entry in enumerate(journal):
        target = runtime / entry["file"]
        if (
            not target.resolve().is_relative_to(runtime / "assets")
            or target.resolve() != target
            or target in targets
            or not target.name.endswith((".scene", ".terrain", ".terrain.meta"))
            or type(entry["existing"]) is not bool
        ):
            raise ValueError("Unsafe journal entry")
        original = root / f"{index}.old" if entry["existing"] else None
        staged = root / f"{index}.next"
        if not staged.is_file() or (original and not original.is_file()):
            raise ValueError("Incomplete backups")
        if original and not target.exists():
            raise ValueError(f"External deletion detected in {target}")
        if target.exists() and not any(
            p and filecmp.cmp(target, p, shallow=False) for p in (staged, original)
        ):
            raise ValueError(f"External changes detected in {target}")
        targets[target] = original
    if apply:
        for target, original in reversed(targets.items()):
            if original is None:
                target.unlink(missing_ok=True)
                continue
            with (
                tempfile.NamedTemporaryFile(dir=root, delete=False) as temp,
                original.open("rb") as stream,
            ):
                shutil.copyfileobj(stream, temp)
            os.replace(temp.name, target)
        root.rename(root.with_name("restored-" + uuid4().hex))
    return list(map(str, targets))
