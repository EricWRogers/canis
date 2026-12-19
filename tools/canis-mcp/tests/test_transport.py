"""Exercise the real local transport without starting a graphics context."""

import os
import subprocess
import time
from pathlib import Path

import pytest

from canis_mcp.editor import Editors, rpc


@pytest.mark.skipif(
    not os.getenv("CANIS_TRANSPORT_TEST"), reason="requires the local transport fixture"
)
def test_two_instances(tmp_path):
    exe = Path(os.environ["CANIS_TRANSPORT_TEST"]).resolve()
    client = Editors(tmp_path, {})
    processes = []
    try:
        for _ in range(2):
            processes.append(subprocess.Popen([exe], cwd=tmp_path))
        deadline = time.monotonic() + 8
        while len(endpoints := client.discover()) < 2:
            assert time.monotonic() < deadline and all(
                p.poll() is None for p in processes
            )
            time.sleep(0.03)
        assert {v["pid"] for v in endpoints.values()} == {p.pid for p in processes}
        for endpoint in endpoints.values():
            with pytest.raises((EOFError, OSError)):
                rpc(dict(endpoint, secret="invalid"), "attach", {})
            for _ in range(5):
                assert rpc(endpoint, "ping", {}) == {"received": "ping"}
            assert rpc(endpoint, "capture_viewport", {}).data
            assert rpc(endpoint, "shutdown", {}) == {"received": "shutdown"}
        for p in processes:
            assert p.wait(5) == 0
        assert not list(client.directory.glob("*.json"))
        audit = (client.directory / "audit.jsonl").read_text()
        for endpoint in endpoints.values():
            assert endpoint["secret"] not in audit
    finally:
        for p in processes:
            if p.poll() is None:
                p.terminate()
                p.wait(5)


def test_interrupted_apply_never_retries(tmp_path, monkeypatch):
    import asyncio

    from canis_mcp import editor

    client = Editors(tmp_path, {})
    client.sessions["session"] = {}
    calls = []

    def dropped(endpoint, method, params):
        calls.append(method)
        raise EOFError()

    monkeypatch.setattr(editor, "rpc", dropped)
    with pytest.raises(
        RuntimeError, match="outcome_unknown.*canis_get_operation.*courtyard"
    ):
        asyncio.run(client.call("apply_edits", "session", operationKey="courtyard"))
    assert calls == ["apply_edits"]
