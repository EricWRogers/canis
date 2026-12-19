import asyncio
import json

import pytest

from canis_mcp.harness import Profile, Run


def run_for(tmp_path):
    run = Run(
        Profile(
            runtime=tmp_path / "runtime",
            artifacts=tmp_path / "runs",
            scenes={"test": "assets/test.scene"},
            executable="test",
        ),
        "test",
        "game",
        1,
    )
    run.out.mkdir(parents=True)
    return run


@pytest.mark.parametrize("bad", ["unknown", "malformed", "eof", "partial", "delay"])
def test_failed_step(tmp_path, bad):
    async def check():
        run = run_for(tmp_path)
        records = {
            "unknown": b"CANIS_INTERACTIVE_ERROR {}\n",
            "malformed": b"CANIS_INTERACTIVE_FRAME {bad}\n",
            "partial": b"CANIS_INTERACTIVE_FRAME "
            + json.dumps({"frame": 5, "label": "initial"}).encode(),
            "eof": b"",
            "delay": b"",
        }
        stream = asyncio.StreamReader()
        stream.feed_data(records[bad])
        if bad != "delay":
            stream.feed_eof()
        run.readers = [asyncio.create_task(run.read(stream, "stdout"))]
        with pytest.raises(RuntimeError):
            await run.execute(run.observe, 0.05, "initial", 1)
        assert run.state == "failed"
        if bad == "delay":
            assert "TimeoutError" in run.failure

    asyncio.run(check())


def test_capture_confined(tmp_path):
    run = run_for(tmp_path)
    secret = tmp_path / "other"
    secret.write_text("not a capture")
    with pytest.raises(ValueError, match="invalid_artifact"):
        run.read_artifact(secret, 32)
    large = run.out / "large"
    large.write_bytes(b"a" * 100)
    with pytest.raises(ValueError, match="artifact_too_large"):
        run.read_artifact(large, 32)


def test_logs(tmp_path):
    run = run_for(tmp_path)
    for n in range(1050):
        run.log("stderr", str(n))
    page = run.page(0, 5)
    assert page["truncated"] and page["nextCursor"] == 55
    assert run.page(55, 2)["entries"][0]["message"] == "55"


def test_sensitive_logs(tmp_path):
    run = run_for(tmp_path)
    run.log("stderr", f"API_KEY=example-value {run.runtime}/assets")
    message = run.page(0, 1)["entries"][0]["message"]
    assert "example-value" not in message and str(run.root) not in message


@pytest.mark.parametrize("failure", ["cancel", "killed", "busy", "shutdown"])
def test_owned_process(tmp_path, failure):
    import os
    import sys

    async def check():
        run = run_for(tmp_path)
        run.proc = await asyncio.create_subprocess_exec(
            sys.executable,
            "-c",
            "import time;time.sleep(60)",
            stdin=asyncio.subprocess.PIPE,
            stdout=asyncio.subprocess.PIPE,
            stderr=asyncio.subprocess.PIPE,
            start_new_session=os.name != "nt",
        )
        run.readers = [
            asyncio.create_task(run.read(getattr(run.proc, k), k))
            for k in ("stdout", "stderr")
        ]
        try:
            if failure == "shutdown":
                with pytest.raises(RuntimeError, match="TimeoutError"):
                    await run.execute(run.end, 0.05)
            else:
                pending = asyncio.create_task(run.execute(run.observe, 2, "initial", 1))
                await asyncio.sleep(0.03)
                if failure == "busy":
                    with pytest.raises(RuntimeError, match="busy"):
                        await run.execute(run.observe, 0.1, "initial", 1)
                if failure == "killed":
                    run.proc.kill()
                    with pytest.raises(RuntimeError, match="EOF"):
                        await pending
                else:
                    pending.cancel()
                    with pytest.raises(asyncio.CancelledError):
                        await pending
            assert run.proc.returncode is not None and run.state == "failed"
        finally:
            await run.cleanup()

    asyncio.run(check())


def test_prune_across_sessions(tmp_path):
    run = run_for(tmp_path)
    run.profile.keep_runs = 1
    old = run.root.parent / ("a" * 32)
    old.mkdir()
    (old / "complete.json").write_text(json.dumps({"session": old.name}))
    run.prune()
    assert run.root.exists() and not old.exists()


def test_child_isolation(tmp_path, monkeypatch):
    run = run_for(tmp_path)
    for key in [
        "CANIS_PLAYER_PREFS_PATH",
        "CANIS_PROFILE_OUTPUT",
        "CANIS_CPU_FRAME_OUTPUT",
        "CANIS_EXPORT_MANAGED",
        "CANIS_START_SCENE",
        "CANIS_MCP",
        "CANIS_MCP_FAULTS",
    ]:
        monkeypatch.setenv(key, "user-setting")
    env = run.child_environment()
    assert env["CANIS_PLAYER_PREFS_PATH"] == str(run.root / "player-prefs.yaml")
    assert env["CANIS_PROJECT"] == str(run.runtime)
    assert "user-setting" not in env.values()


def test_protocol_queue_overflow(tmp_path):
    async def check():
        run = run_for(tmp_path)
        reader = asyncio.StreamReader()
        reader.feed_data(b"CANIS_INTERACTIVE_ACK {}\n" * 40)
        reader.feed_eof()
        await run.read(reader, "stdout")
        assert run.records.full()
        while run.records.qsize() > 1:
            run.records.get_nowait()
        with pytest.raises(RuntimeError, match="overflow"):
            await run.execute(run.expect, 1, "INTERACTIVE_ACK")
        assert run.state == "failed"

    asyncio.run(check())


def test_capture_quota(tmp_path):
    async def check():
        run = run_for(tmp_path)
        run.profile.quota_mb = 1
        path = run.out / "oversized.png"
        path.write_bytes(b"x" * ((1 << 20) + 1))
        body = {
            "frame": 1,
            "time": 0,
            "label": "initial",
            "path": str(path),
            "scriptEditor": False,
            "playing": False,
            "playPending": False,
        }
        run.records.put_nowait(("CANIS_INTERACTIVE_FRAME", json.dumps(body)))
        with pytest.raises(RuntimeError, match="quota_exceeded"):
            await run.execute(run.observe, 1, "initial", 1)
        assert run.state == "failed" and not run.images

    asyncio.run(check())


def test_setup_without_execution(tmp_path):
    import tomllib
    from pathlib import Path

    from canis_mcp.server import check_profile

    profile = run_for(tmp_path).profile
    report = check_profile(profile)
    assert not report["testReady"] and report["missingScenes"] == ["test"]
    assert (
        report["version"]
        == tomllib.loads((Path(__file__).parents[1] / "pyproject.toml").read_text())[
            "project"
        ]["version"]
    )
    (profile.runtime / "assets").mkdir(parents=True)
    (profile.runtime / "assets/test.scene").touch()
    executable = profile.runtime / profile.executable
    executable.touch()
    executable.chmod(0o700)
    assert check_profile(profile)["testReady"]
    (profile.runtime / "user_settings/mcp/recovery").mkdir(parents=True)
    assert check_profile(profile)["recoveryRequired"]
