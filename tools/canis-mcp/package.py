"""Build the standalone stdio server on the target operating system."""

from pathlib import Path

from PyInstaller.__main__ import run

if __name__ == "__main__":
    root = Path(__file__).resolve().parent
    run(
        [
            "--noconfirm",
            "--name",
            "canis-mcp",
            "--onedir",
            "--add-data",
            f"{root.parents[1] / 'LICENSE'}:.",
            "--paths",
            str(root / "src"),
            "--copy-metadata",
            "mcp",
            "--distpath",
            str(root / "dist"),
            "--workpath",
            str(root / "build"),
            "--specpath",
            str(root / "build"),
            str(root / "launch.py"),
        ]
    )
