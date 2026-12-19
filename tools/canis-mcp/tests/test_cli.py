import asyncio
import os
import subprocess
import sys

import pytest
from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client

from canis_mcp.harness import Profile
from canis_mcp.profile import initialize


@pytest.fixture
def runtime(tmp_path):
    root = tmp_path / "Studio Game"
    (root / "project_settings").mkdir(parents=True)
    (root / "project_settings/project.canis").write_text(
        'executableName: "studio"\nlaunchScene: 123\n'
    )
    for folder in ("a", "b"):
        scene = root / "assets" / folder / "plain.scene"
        scene.parent.mkdir(parents=True)
        scene.write_text("Entities: []")
    return root


def test_discovery(runtime, tmp_path):
    output = tmp_path / "profile.json"
    initialize(runtime, output)
    profile = Profile.load(output)
    assert profile.runtime == runtime
    assert profile.executable == ("studio.exe" if os.name == "nt" else "studio")
    assert profile.readers == {}
    assert profile.scenes == {
        "a/plain": "assets/a/plain.scene",
        "b/plain": "assets/b/plain.scene",
    }
    assert not profile.artifacts.is_relative_to(runtime)
    with pytest.raises(FileExistsError):
        initialize(runtime, output, "new-name")
    assert Profile.load(output) == profile


def test_invalid_profile(runtime, tmp_path):
    output = tmp_path / "profile.json"
    with pytest.raises(ValueError, match="outside"):
        initialize(runtime, runtime / "profile.json")
    with pytest.raises(ValueError, match="without a path"):
        initialize(runtime, output, "../app")
    for scene in runtime.rglob("*.scene"):
        scene.unlink()
    with pytest.raises(ValueError, match="No .scene"):
        initialize(runtime, output)
    assert not output.exists()


@pytest.mark.skipif(os.name == "nt", reason="symlinks require elevated permissions")
def test_linked_scene(runtime, tmp_path):
    outside = tmp_path / "private.scene"
    outside.touch()
    (runtime / "assets/link.scene").symlink_to(outside)
    output = tmp_path / "profile.json"
    initialize(runtime, output)
    assert "link" not in Profile.load(output).scenes


def test_handshake(runtime, tmp_path):
    exe = os.environ.get("CANIS_MCP_BIN")
    cmd = [exe] if exe else [sys.executable, "-m", "canis_mcp.server"]
    subprocess.run([*cmd, "init", "--runtime", runtime], cwd=tmp_path, check=True)
    server = StdioServerParameters(
        command=cmd[0],
        args=cmd[1:] + ["--profile", "canis-mcp.json"],
        cwd=tmp_path,
        env=dict(os.environ),
    )

    async def connect():
        async with (
            stdio_client(server) as (read, write),
            ClientSession(read, write) as client,
        ):
            await client.initialize()
            tools = {tool.name: tool for tool in (await client.list_tools()).tools}
            assert "canis_list_components" in tools
            assert "a/plain" in tools["canis_start_test"].description

    asyncio.run(connect())
