"""Supervise one interactive Canis process. Child stdout is never MCP stdout."""

import asyncio
import hashlib
import io
import json
import math
import os
import platform
import re
import shutil
import signal
import sys
import time
from collections import deque
from pathlib import Path
from typing import Annotated, Literal
from uuid import uuid4

import anyio
import psutil
from PIL import Image
from pydantic import BaseModel, ConfigDict, Field, FiniteFloat

Action = Literal["down", "up", "press"]
Axis = Annotated[float, Field(ge=-1, le=1)]
Trigger = Annotated[float, Field(ge=0, le=1)]
Key = Annotated[str, Field(pattern=r"^[A-Za-z0-9 +_-]{1,32}$")]


class Strict(BaseModel):
    model_config = ConfigDict(extra="forbid", allow_inf_nan=False)


class Mouse(Strict):
    delta: tuple[FiniteFloat, FiniteFloat] | None = None
    position: tuple[FiniteFloat, FiniteFloat] | None = None
    wheel: int | None = Field(None, ge=-100, le=100)
    buttons: dict[Literal["left", "right"], Action] | None = None


class Gamepad(Strict):
    connected: bool | None = None
    leftStick: tuple[Axis, Axis] | None = None
    rightStick: tuple[Axis, Axis] | None = None
    leftTrigger: Trigger | None = None
    rightTrigger: Trigger | None = None
    buttons: dict[Key, Action] | None = None


class Pose(Strict):
    position: tuple[FiniteFloat, FiniteFloat, FiniteFloat] | None = None
    rotation: tuple[FiniteFloat, FiniteFloat, FiniteFloat] | None = None
    quaternion: tuple[FiniteFloat, FiniteFloat, FiniteFloat, FiniteFloat] | None = None
    valid: bool | None = None


class Hand(Pose):
    grip: Pose | None = None
    aim: Pose | None = None
    trigger: Trigger | None = None
    squeeze: Trigger | None = None


class Tracking(Strict):
    head: Pose | None = None
    left: Hand | None = None
    right: Hand | None = None
    focus: bool | None = None


class Inputs(Strict):
    vr: Tracking | None = None
    keyboard: dict[Key, Action] | None = None
    mouse: Mouse | None = None
    gamepad: Gamepad | None = None
    focus: bool | None = None


class Event(Inputs):
    time: float = Field(ge=0)


class Profile(Strict):
    runtime: Path
    executable: str
    scenes: dict[str, str]
    readers: dict[str, list[str]] = Field(default_factory=dict)
    artifacts: Path
    startup_seconds: float = Field(60, gt=0)
    step_seconds: float = Field(30, gt=0)
    shutdown_seconds: float = Field(5, gt=0)
    quota_mb: int = Field(256, ge=1)
    keep_runs: int = Field(4, ge=1, le=100)

    @classmethod
    def load(cls, path: Path):
        config = cls.model_validate_json(path.read_bytes())
        config.runtime = (path.parent / config.runtime).resolve()
        config.artifacts = (path.parent / config.artifacts).resolve()
        if config.artifacts.is_relative_to(config.runtime):
            raise ValueError("Store artifacts outside the copied runtime")
        if sys.platform == "win32" and not config.executable.lower().endswith(".exe"):
            config.executable += ".exe"
        return config


def png(data: bytes):
    with Image.open(io.BytesIO(data), formats=["PNG"]) as image:
        if image.width * image.height > 16777216:
            raise ValueError("image_too_large")
        image.verify()
        return image.size


class Run:
    def __init__(self, profile: Profile, scene: str, mode: str, seed: int):
        self.profile = profile
        self.id = uuid4().hex
        self.root = profile.artifacts / self.id
        self.runtime = self.root / "runtime"
        self.out = self.root / "captures"
        self.meta = {
            "session": self.id,
            "scene": scene,
            "mode": mode,
            "seed": seed,
            "platform": platform.system(),
            "delta": 1 / 60,
        }
        self.scene = profile.scenes.get(scene)
        self.state = "starting"
        self.frame = 0
        self.last = {}
        self.result = None
        self.proc = None
        self.readers = []
        self.records = asyncio.Queue(maxsize=32)
        self.logs = deque(maxlen=1000)
        self.cursor = 0
        self.images = {}
        self.lock = asyncio.Lock()
        self.failure = None

    def status(self):
        return {
            **self.meta,
            "state": self.state,
            "observation": self.last,
            "pending": self.lock.locked(),
            "failure": self.failure,
            "capabilities": ["step", "logs", "capture", "end"],
        }

    def redact(self, text):
        for path, replacement in (
            (self.runtime, "<runtime>"),
            (self.root, "<run>"),
            (self.profile.runtime, "<project>"),
            (Path.home(), "<home>"),
        ):
            text = text.replace(str(path), replacement)
        return re.sub(
            r"(?i)\b(password|secret|token|api[_-]?key)\s*[:=]\s*[^\s,]+",
            r"\1=<redacted>",
            text,
        )

    def log(self, source, text):
        self.cursor += 1
        self.logs.append(
            {"id": self.cursor, "source": source, "message": self.redact(text[:4096])}
        )

    def page(self, after, limit):
        entries = [x for x in self.logs if x["id"] > after][:limit]
        return {
            "entries": entries,
            "truncated": bool(entries and entries[0]["id"] > after + 1),
            "nextCursor": entries[-1]["id"] if entries else after,
        }

    def record(self, value):
        with (self.root / "replay.jsonl").open("a", encoding="utf8") as stream:
            print(json.dumps(value), file=stream)

    def prune(self):
        # Only retire recognized, finalized runs. Other server instances may still
        # own live children or be finishing their cleanup in this directory.
        completed = []
        for marker in self.profile.artifacts.glob("*/complete.json"):
            folder = marker.parent
            if (
                folder.is_symlink()
                or marker.is_symlink()
                or not re.fullmatch("[0-9a-f]{32}", folder.name)
                or (folder / "runtime").exists()
            ):
                continue
            try:
                if (
                    marker.stat().st_size < 65536
                    and json.loads(marker.read_bytes()).get("session") == folder.name
                ):
                    completed.append((marker.stat().st_mtime_ns, folder))
            except (OSError, ValueError, AttributeError):
                continue
        for _, folder in sorted(completed, reverse=True)[self.profile.keep_runs - 1 :]:
            try:
                shutil.rmtree(folder)
            except FileNotFoundError:
                pass

    def prepare(self):
        src = self.profile.runtime
        for name in [self.scene, self.profile.executable]:
            if (
                not name
                or Path(name).is_absolute()
                or not (src / name).resolve().is_relative_to(src)
                or not (src / name).is_file()
            ):
                raise ValueError("missing_scene_or_executable")
        self.prune()
        self.root.mkdir(parents=True, mode=0o700)
        self.out.mkdir(mode=0o700)
        self.meta["started"] = time.time()
        self.meta["scenePath"] = self.scene
        git = src.parent / ".git"
        if (git / "HEAD").is_file():
            head = (git / "HEAD").read_text().strip()
            if head.startswith("ref: refs/"):
                ref = git / head[5:]
                head = ref.read_text().strip() if ref.is_file() else ""
            if re.fullmatch("[0-9a-f]{40,64}", head):
                self.meta["projectRevision"] = head
        shutil.copytree(
            src,
            self.runtime,
            ignore=shutil.ignore_patterns(
                "user_settings", "*.log", "*Tests", "*Tests.exe"
            ),
        )
        for source in (
            self.runtime / self.scene,
            self.runtime / self.profile.executable,
        ):
            if not source.resolve().is_relative_to(self.runtime):
                raise ValueError("invalid_runtime_copy")
        with (self.runtime / self.scene).open("rb") as f:
            self.meta["sceneSha256"] = hashlib.file_digest(f, "sha256").hexdigest()
        with (self.runtime / self.profile.executable).open("rb") as f:
            self.meta["binarySha256"] = hashlib.file_digest(f, "sha256").hexdigest()
        self.record(self.meta)

    async def read(self, pipe, source):
        try:
            while line := await pipe.readline():
                text = line.decode(errors="replace").rstrip()
                prefix, _, body = text.partition(" ")
                if source == "stdout" and prefix in {
                    "CANIS_INTERACTIVE_ACK",
                    "CANIS_INTERACTIVE_FRAME",
                    "CANIS_INTERACTIVE_ERROR",
                    "CANIS_TEST_RESULT",
                }:
                    if self.records.full():
                        self.records.get_nowait()
                        self.records.put_nowait(("overflow", ""))
                        return
                    self.records.put_nowait((prefix, body))
                else:
                    self.log(source, text)
        finally:
            if source == "stdout" and not self.records.full():
                self.records.put_nowait(("EOF", ""))

    async def expect(self, name):
        prefix, body = await self.records.get()
        if prefix != "CANIS_" + name:
            raise RuntimeError(f"protocol_error expected {name}, received {prefix}")
        item = json.loads(body)
        if not isinstance(item, dict):
            raise ValueError("invalid_record")  # noqa: TRY004 - malformed protocol value
        return item

    def read_artifact(self, path, limit):
        file = Path(path)
        if file.is_symlink() or file.resolve().parent != self.out or not file.is_file():
            raise ValueError("invalid_artifact")
        with file.open("rb") as stream:
            data = stream.read(limit + 1)
        if len(data) > limit:
            raise ValueError("artifact_too_large")
        return data

    def capture(self, label):
        if label not in self.images:
            raise ValueError("unknown_capture")
        return self.read_artifact(self.images[label], 16 << 20)

    async def observe(self, label, count):
        data = await self.expect("INTERACTIVE_FRAME")
        if (
            type(data.get("frame")) is not int
            or data["frame"] != self.frame + count
            or data.get("label") != label
            or not isinstance(data.get("path"), str)
            or not isinstance(data.get("time"), (int, float))
            or not math.isfinite(data["time"])
            or data["time"] < self.last.get("time", 0)
            or not all(
                type(data.get(k)) is bool
                for k in ("scriptEditor", "playing", "playPending")
            )
        ):
            raise ValueError("frame_mismatch")
        if (
            sum(p.stat().st_size for p in self.out.iterdir())
            > self.profile.quota_mb << 20
        ):
            raise ValueError("quota_exceeded")
        path = data.pop("path")
        size = await asyncio.to_thread(png, self.read_artifact(path, 16 << 20))
        self.images[label] = path
        self.frame = data["frame"]
        observation = dict(**data, capture=label, size=size, source="framebuffer")
        if label == "initial":
            self.meta["resolution"] = size
        self.record({"observation": observation})
        if label != "final":
            self.last = observation

    def child_environment(self):
        env = dict(
            os.environ,
            CANIS_PROJECT=str(self.runtime),
            CANIS_PLAYER_PREFS_PATH=str(self.root / "player-prefs.yaml"),
        )
        for key in (
            "CANIS_MCP",
            "CANIS_MCP_FAULTS",
            "CANIS_MCP_TEST_INTERRUPT",
            "CANIS_PROFILE_OUTPUT",
            "CANIS_CPU_FRAME_OUTPUT",
            "CANIS_EXPORT_MANAGED",
            "CANIS_START_SCENE",
            "CANIS_EDITOR",
            "CANIS_EDITOR_RUNTIME",
        ):
            env.pop(key, None)
        if getattr(sys, "frozen", False):
            for key in ("LD_LIBRARY_PATH", "DYLD_LIBRARY_PATH"):
                if key + "_ORIG" in env:
                    env[key] = env[key + "_ORIG"]
                else:
                    env.pop(key, None)
        return env

    async def start(self):
        await anyio.to_thread.run_sync(self.prepare)
        env = self.child_environment()
        flag = (
            "--interactive-editor-test"
            if self.meta["mode"] == "editor"
            else "--interactive-test"
        )
        self.proc = await asyncio.create_subprocess_exec(
            str(self.runtime / self.profile.executable),
            flag,
            *(["--vr-sim"] if self.meta["mode"] == "vr-sim" else []),
            "--offscreen",
            "--launch-scene",
            self.scene,
            "--capture-dir",
            str(self.out),
            "--fixed-delta",
            str(self.meta["delta"]),
            "--seed",
            str(self.meta["seed"]),
            env=env,
            cwd=self.runtime,
            stdin=asyncio.subprocess.PIPE,
            stdout=asyncio.subprocess.PIPE,
            stderr=asyncio.subprocess.PIPE,
            start_new_session=os.name != "nt",
            limit=1 << 20,
        )
        self.readers = [
            asyncio.create_task(self.read(getattr(self.proc, k), k))
            for k in ("stdout", "stderr")
        ]
        await self.observe("initial", 1)
        self.state = "ready"
        return self.status() | {"pending": False}

    async def send(self, command):
        self.record({"input": command})
        self.proc.stdin.write(json.dumps(command).encode() + b"\n")
        await self.proc.stdin.drain()
        ack = await self.expect("INTERACTIVE_ACK")
        if ack != {
            "frames": command["frames"],
            "capture": command["capture"],
            "stop": command.get("stop", False),
        }:
            raise ValueError("ack_mismatch")
        await self.observe(command["capture"], command["frames"])

    async def step(self, command):
        await self.send(command)
        return self.last

    async def end(self):
        await self.send({"stop": True, "frames": 1, "capture": "final"})
        result = await self.expect("TEST_RESULT")
        manifest = json.loads(self.read_artifact(result["manifest"], 2 << 20))
        if (
            await self.proc.wait() != 0
            or result["exitCode"] != 0
            or manifest["exitCode"] != 0
            or manifest["simulationFrame"] != self.frame
            or manifest["exitReason"] != "timeline-complete"
            or result["exitReason"] != manifest["exitReason"]
            or manifest["randomSeed"] != self.meta["seed"]
            or [f["label"] for f in manifest["frames"]] != list(self.images)
        ):
            raise ValueError("invalid_result")
        self.result = {
            "exitCode": 0,
            "exitReason": manifest["exitReason"],
            "finalFrame": self.frame,
            "lastObservation": self.last,
            "session": self.id,
        }
        self.record(self.result)
        (self.root / "complete.json").write_text(
            json.dumps(self.result), encoding="utf8"
        )
        self.state = "ended"
        await self.cleanup()
        return self.result

    async def cleanup(self):
        with anyio.CancelScope(shield=True):
            for task in self.readers:
                task.cancel()
            if self.proc:
                self.proc.stdin.close()
                if self.proc.returncode is None:
                    if os.name == "nt":
                        try:
                            children = psutil.Process(self.proc.pid).children(
                                recursive=True
                            )
                        except psutil.NoSuchProcess:
                            children = []
                        for child in children:
                            try:
                                child.kill()
                            except psutil.NoSuchProcess:
                                pass
                        self.proc.kill()
                    else:
                        try:
                            os.killpg(self.proc.pid, signal.SIGKILL)
                        except ProcessLookupError:
                            pass
                for stream in (self.proc.stdout, self.proc.stderr):
                    if stream:
                        # Drain buffered data left when a command is cancelled.
                        while not stream.at_eof():
                            try:
                                async with asyncio.timeout(0.5):
                                    if not await stream.read(65536):
                                        break
                            except (TimeoutError, RuntimeError):
                                break
                await self.proc.wait()
            await asyncio.gather(*self.readers, return_exceptions=True)
            if self.runtime.exists():
                await anyio.to_thread.run_sync(shutil.rmtree, self.runtime)

    async def execute(self, method, timeout, *args):
        if self.lock.locked():
            raise RuntimeError("busy")
        async with self.lock:
            if self.state not in ("ready", "starting"):
                raise RuntimeError("session_closed")
            try:
                async with asyncio.timeout(timeout):
                    return await method(*args)
            except BaseException as exc:
                self.state = "failed"
                self.failure = type(exc).__name__ + ": " + self.redact(str(exc)[:512])
                if self.root.exists():
                    try:
                        self.record(
                            {
                                "failure": self.failure,
                                "frame": self.frame,
                                "logs": list(self.logs)[-12:],
                            }
                        )
                    except OSError:
                        pass
                await self.cleanup()
                if isinstance(exc, Exception):
                    raise RuntimeError(  # noqa: TRY004 - wrap session failures uniformly
                        f"session {self.id} failed: {self.failure}"
                    ) from exc
                raise
