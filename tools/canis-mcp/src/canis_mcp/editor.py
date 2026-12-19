"""Local editor RPC. Discovery stays private to the trusted profile."""

import asyncio
import io
import json
import os
import re
import socket
import struct
import time
from pathlib import Path
from typing import Annotated, Any, Literal
from uuid import uuid4

import psutil
from mcp.server.fastmcp import FastMCP, Image
from PIL import Image as Pillow
from pydantic import Field

from canis_mcp.layout import Length, Region, check, expand

# Keep the bridge code as a stable prefix. Recovery never retries a write.
RECOVERY = {
    "busy": "Finish active drags, close modal dialogs and wait for compilation before retrying.",
    "stale_scene": "Read canis_get_scene again and resolve entities on the active tab.",
    "stale_revision": "Review the current scene and its new revision before requesting changes.",
    "stale_cursor": "Restart pagination from offset zero using the latest scene revision.",
    "stale_history": "Wait for the editor to finish recording history, then review a new preview.",
    "expired_preview": "Request a new preview and review its changes before applying.",
    "local_approval_required": "Approve the current preview in the editor's Windows menu.",
    "disk_conflict": "Reconcile external file changes in the editor before saving.",
    "recovery_required": "Close the editor and check the local recovery journal.",
    "shared_terrain_tab": "Review the other open tabs referencing this terrain before continuing.",
    "invalid_session": "List editors and attach again. Review the last change before retrying.",
    "already_attached": "Detach the existing client or disconnect it from the editor.",
    "key_conflict": "Query canis_get_operation for the original key. Use a fresh key for a different edit.",
}


def explain_error(code):
    if code.endswith("_denied"):
        return f"{code}. Check the grants in the editor's Windows menu."
    if code in RECOVERY:
        return f"{code}. {RECOVERY[code]}"
    return code


def read_exact(stream, size):
    data = bytearray()
    while len(data) < size:
        chunk = stream.read(size - len(data))
        if not chunk:
            raise EOFError("editor disconnected")
        data.extend(chunk)
    return bytes(data)


def exchange(stream, endpoint, method, params):
    request_id = uuid4().hex
    body = json.dumps(
        {
            "version": 1,
            "deadlineMs": 5000,
            "id": request_id,
            "secret": endpoint["secret"],
            "method": method,
            "params": params,
        },
        allow_nan=False,
    ).encode()
    if len(body) > 262144:
        raise ValueError("request_too_large")
    stream.write(struct.pack("<I", len(body)) + body)
    stream.flush()
    size = struct.unpack("<I", read_exact(stream, 4))[0]
    if not 0 < size <= 4 << 20:
        raise ValueError("invalid_response_size")
    response = json.loads(read_exact(stream, size))
    if response.get("id") != request_id or response.get("version") != 1:
        raise ValueError("invalid_response")
    if os.name == "nt" and not response["bytes"]:
        stream.write(b"1")
    if "error" in response:
        raise RuntimeError(explain_error(response["error"]))
    result = response["result"]
    if method in ("capture_viewport", "preview_viewport"):
        w, h = result["width"], result["height"]
        if not (
            w > 0 and h > 0 and w * h <= 16777216 and w * h * 4 == response["bytes"]
        ):
            raise ValueError("invalid_dimensions")
        pixels = read_exact(stream, w * h * 4)
        if os.name == "nt":
            stream.write(b"1")
        image = Pillow.frombytes("RGBA", (w, h), pixels, "raw", "RGBA", 0, -1)
        buffer = io.BytesIO()
        image.save(buffer, format="PNG")
        return Image(data=buffer.getvalue(), format="png")
    return result


def rpc(endpoint, method, params):
    if os.name == "nt":
        # A previous client's final acknowledgement may still be in transit.
        # Retry only opening a busy pipe. Never resend an operation.
        deadline = time.monotonic() + 5
        while True:
            try:
                stream = open(endpoint["address"], "r+b", buffering=0)  # noqa: SIM115 - managed after retry loop
                break
            except OSError as error:
                if (
                    getattr(error, "winerror", None) != 231 and error.errno != 16
                ) or time.monotonic() >= deadline:
                    raise
                time.sleep(0.01)
        with stream:
            return exchange(stream, endpoint, method, params)
    with socket.socket(socket.AF_UNIX) as sock:
        sock.settimeout(10)
        sock.connect(endpoint["address"])
        with sock.makefile("rwb") as stream:
            return exchange(stream, endpoint, method, params)


class Editors:
    def __init__(self, runtime: Path, readers):
        self.readers = readers
        self.directory = runtime / "user_settings" / "mcp"
        self.sessions = {}
        self.lock = asyncio.Lock()

    def discover(self):
        results = {}
        for path in self.directory.glob("*.json"):
            if not re.fullmatch("[a-f0-9]{32}", path.stem) or path.is_symlink():
                continue
            try:
                if path.stat().st_size > 4096:
                    continue
                info = json.loads(path.read_bytes())
                if (
                    not psutil.pid_exists(info["pid"])
                    or info["instance"] != path.stem
                    or info["version"] != 1
                ):
                    continue
                if os.name == "nt":
                    if info["address"] != "\\\\.\\pipe\\canis-" + path.stem:
                        continue
                elif (
                    info["address"] != "/tmp/canis-" + path.stem + ".sock"
                    or path.stat().st_uid != os.getuid()
                    or not Path(info["address"]).is_socket()
                ):
                    continue
                results[path.stem] = info
            except (OSError, KeyError, ValueError, TypeError):
                continue
        return results

    async def call(self, method, session, **kwargs):
        async with self.lock:
            if session not in self.sessions:
                raise ValueError("unknown_session")
            try:
                result = await asyncio.to_thread(
                    rpc, self.sessions[session], method, dict(session=session, **kwargs)
                )
            except (OSError, EOFError) as error:
                if method == "apply_edits":
                    key = kwargs["operationKey"]
                    raise RuntimeError(
                        f"outcome_unknown. Query canis_get_operation with operation {key!r} before making another edit."
                    ) from error
                if method in {"undo", "redo", "save_scene", "play", "stop"}:
                    raise RuntimeError(
                        f"outcome_unknown. Inspect the scene and history before repeating {method}."
                    ) from error
                raise RuntimeError(
                    "disconnected. Check the editor and session before retrying."
                ) from error
            if method == "get_logs":
                for entry in result["entries"]:
                    message = (
                        entry["message"]
                        .replace(str(self.directory.parent.parent), "<project>")
                        .replace(str(Path.home()), "<home>")
                    )
                    entry["message"] = re.sub(
                        r"(?i)\b(password|secret|token|api[_-]?key)\s*[:=]\s*[^\s,]+",
                        r"\1=<redacted>",
                        message,
                    )
            if method == "detach":
                del self.sessions[session]
            return result

    async def close(self):
        for session in list(self.sessions):
            try:
                await self.call("detach", session)
            except (OSError, RuntimeError, ValueError, EOFError):
                pass

    def register(self, server: FastMCP):
        @server.tool()
        async def canis_list_editors() -> dict[str, Any]:
            """List local editor instance IDs for the configured project."""
            return {"instances": sorted(self.discover())}

        @server.tool()
        async def canis_attach(instance: str) -> dict[str, Any]:
            """Attach to a specific opted-in Canis editor and obtain its current scene token."""
            async with self.lock:
                endpoint = self.discover().get(instance)
                if not endpoint:
                    raise ValueError("unknown_editor")
                result = await asyncio.to_thread(
                    rpc, endpoint, "attach", {"readers": self.readers}
                )
                self.sessions[result["session"]] = endpoint
                return result

        @server.tool()
        async def canis_detach(session: str) -> dict[str, Any]:
            """Release editor control without closing it or changing Play."""
            return await self.call("detach", session)

        @server.tool()
        async def canis_get_scene(session: str) -> dict[str, Any]:
            """Inspect mode, scene token, tab, history, dirty state and revision."""
            return await self.call("get_scene", session)

        @server.tool()
        async def canis_list_components(
            session: str,
            offset: Annotated[int, Field(ge=0)] = 0,
            limit: Annotated[int, Field(ge=1, le=100)] = 50,
        ) -> dict[str, Any]:
            """List registered native components, scripts and field names. Profile readers control access to values."""
            return await self.call(
                "list_components", session, offset=offset, limit=limit
            )

        @server.tool()
        async def canis_list_entities(
            session: str,
            sceneToken: str,
            offset: Annotated[int, Field(ge=0)] = 0,
            limit: Annotated[int, Field(ge=1, le=100)] = 50,
            name: str = "",
            component: str = "",
            expectedRevision: int | None = None,
        ) -> dict[str, Any]:
            """Filter by name substring or full component name. Pass next as offset and revision as expectedRevision until next is null."""
            return await self.call(
                "list_entities",
                session,
                sceneToken=sceneToken,
                offset=offset,
                limit=limit,
                name=name,
                component=component,
                expectedRevision=expectedRevision,
            )

        @server.tool()
        async def canis_get_entity(
            session: str,
            sceneToken: str,
            uuid: Annotated[str, Field(pattern="^[0-9]{1,20}$")],
        ) -> dict[str, Any]:
            """Read an entity by decimal UUID, with transform, layout and geometry when present."""
            return await self.call(
                "get_entity", session, sceneToken=sceneToken, uuid=uuid
            )

        @server.tool()
        async def canis_play(session: str, sceneToken: str) -> dict[str, Any]:
            """Request editor Play. Poll the returned operation for compilation or failure."""
            return await self.call("play", session, sceneToken=sceneToken)

        @server.tool()
        async def canis_stop(session: str, sceneToken: str) -> dict[str, Any]:
            """Request restoration of the edit scene after Play."""
            return await self.call("stop", session, sceneToken=sceneToken)

        @server.tool()
        async def canis_get_operation(session: str, operation: str) -> dict[str, Any]:
            """Inspect the latest Play or Stop operation, or recover a committed edit by operationKey."""
            return await self.call("get_operation", session, operation=operation)

        @server.tool()
        async def canis_capture_viewport(
            session: str, sceneToken: str, source: Literal["game", "scene", "editor"]
        ) -> Image:
            """Read the current game, scene or editor framebuffer as PNG."""
            return await self.call(
                "capture_viewport", session, sceneToken=sceneToken, source=source
            )

        @server.tool()
        async def canis_describe_component(
            component: Literal[
                "Transform", "BlockoutShape", "RectLayout", "Text", "Terrain"
            ],
        ) -> dict[str, Any]:
            """List the supported field names and coordinate conventions for editing."""
            return {
                "Transform": {
                    "writable": ["localPosition", "localScale", "localEulerDegrees"],
                    "type": "xyz triple in parent space, positive scale, rotation in degrees",
                },
                "BlockoutShape": {
                    "operations": [
                        "blockout.create",
                        "blockout.update",
                        "blockout.convert",
                        "blockout.extrude",
                        "blockout.loop_cut",
                        "blockout.dissolve",
                    ],
                    "shape": ["box", "plane", "stairs", "cylinder", "ramp"],
                    "dimensions": "size xyz in local units, steps 1-64, sides 3-64, uvScale xy, collision boolean",
                    "topology": "Specify meshRevision. Convert first, then extrude faces by distance or use edge [a,b] with cuts 1-32 for loop_cut.",
                },
                "Terrain": {
                    "operations": [
                        "terrain.create",
                        "terrain.expand",
                        "terrain.sculpt",
                        "terrain.paint",
                        "terrain.set_layer",
                        "blockout.place_on_terrain",
                    ],
                    "grid": "position XYZ, size XZ, cellSize >= 0.05. Each axis must have an integer number of cells up to 512. Expansion uses source and cardinal direction.",
                    "brush": "tool raise, lower, smooth or flatten. Set radius, strength, optional falloff exponent 0.1-8, passes 1-32, flatten height or paint layer 0-3. Use a world XYZ path with optional spacing or an XZ region with minimum, maximum, columns and rows. Up to 256 samples.",
                    "placement": "target a blockout with optional offset, maxSlope in degrees, maxRelief and align.",
                },
                "RectLayout": {"readOnly": ["size", "pivot", "anchorMin", "anchorMax"]},
                "Text": {"readOnly": ["text"]},
            }[component]

        @server.tool()
        async def canis_preview_edits(
            session: str,
            sceneToken: str,
            expectedRevision: int,
            operations: Annotated[
                list[dict[str, Any]], Field(min_length=1, max_length=128)
            ],
        ) -> dict[str, Any]:
            """Validate a batch. Each op is create, rename, set, add_component, managed.*, blockout.* or terrain.*. Create with alias and name. Target UUID or {"alias":"name"}. For set provide component, field and value."""
            return await self.call(
                "preview_edits",
                session,
                sceneToken=sceneToken,
                expectedRevision=expectedRevision,
                operations=expand(operations),
            )

        @server.tool()
        async def canis_apply_edits(
            session: str, sceneToken: str, preview: str, operationKey: str
        ) -> dict[str, Any]:
            """Apply a reviewed preview once as a single undo step. Use a unique operation key."""
            return await self.call(
                "apply_edits",
                session,
                sceneToken=sceneToken,
                preview=preview,
                operationKey=operationKey,
            )

        @server.tool()
        async def canis_undo(
            session: str, sceneToken: str, expectedRevision: int
        ) -> dict[str, Any]:
            """Undo the last editor history entry at the supplied revision."""
            return await self.call(
                "undo",
                session,
                sceneToken=sceneToken,
                expectedRevision=expectedRevision,
            )

        @server.tool()
        async def canis_redo(
            session: str, sceneToken: str, expectedRevision: int
        ) -> dict[str, Any]:
            """Redo the next editor history entry at the supplied revision."""
            return await self.call(
                "redo",
                session,
                sceneToken=sceneToken,
                expectedRevision=expectedRevision,
            )

        @server.tool()
        async def canis_save_scene(
            session: str,
            sceneToken: str,
            expectedRevision: int,
            files: list[str] | None = None,
        ) -> dict[str, Any]:
            """Write the active scene to disk only when explicitly requested. For terrain pass the reviewed saveFiles list from canis_get_terrain."""
            return await self.call(
                "save_scene",
                session,
                sceneToken=sceneToken,
                expectedRevision=expectedRevision,
                files=files or [],
            )

        @server.tool()
        async def canis_get_terrain(session: str, sceneToken: str) -> dict[str, Any]:
            """List axis-aligned terrain tiles. Use terrain.create with alias, name, position xyz, size xz and cellSize. Expand via terrain.expand with source, alias, name and direction."""
            return await self.call("get_terrain", session, sceneToken=sceneToken)

        @server.tool()
        async def canis_sample_terrain(
            session: str,
            sceneToken: str,
            points: Annotated[list[tuple[float, float]], Field(max_length=512)]
            | None = None,
            region: Region | None = None,
        ) -> dict[str, Any]:
            """Sample world XZ pairs or a row-major region with minimum, maximum, rows and columns. Null marks uncovered points."""
            if (points is None) == (region is None):
                raise ValueError("Supply points or a region")
            if region:
                points = region.points()
            return await self.call(
                "sample_terrain", session, sceneToken=sceneToken, points=points
            )

        @server.tool()
        async def canis_get_blockout(
            session: str,
            sceneToken: str,
            uuid: str,
            offset: Annotated[int, Field(ge=0)] = 0,
        ) -> dict[str, Any]:
            """Read local bounds, primitive settings and editable mesh slots in pages of 64."""
            return await self.call(
                "get_blockout", session, sceneToken=sceneToken, uuid=uuid, offset=offset
            )

        @server.tool()
        async def canis_get_metrics(
            session: str,
            sceneToken: str,
            frames: Annotated[int, Field(ge=1, le=300)] = 60,
        ) -> dict[str, Any]:
            """Read latest draw, CPU, GPU and presentation metrics plus recent profiler samples when recording."""
            return await self.call(
                "get_metrics", session, sceneToken=sceneToken, frames=frames
            )

        @server.tool()
        async def canis_get_managed_types(
            session: str, sceneToken: str, uuid: str
        ) -> dict[str, Any]:
            """List C# attachment candidates for this entity. Preview managed.attach with target UUID and type. Use managed.set with target, token, field and scalar value."""
            return await self.call(
                "get_managed_types", session, sceneToken=sceneToken, uuid=uuid
            )

        @server.tool()
        async def canis_check_layout(
            operations: Annotated[
                list[dict[str, Any]], Field(min_length=1, max_length=128)
            ],
            playerWidth: Length,
            playerHeight: Length,
            maxStep: Length,
            maxSlope: Annotated[float, Field(gt=0, le=90)],
            maxGap: Annotated[float, Field(ge=0)] | None = None,
        ) -> dict[str, Any]:
            """Check proposed blockout.create or blockout.layout operations against player dimensions. Layout requires kind (room, corridor, doorway, platform, stairs), alias, name, base position xyz, size xyz, optional door [width,height]."""
            return check(
                operations, playerWidth, playerHeight, maxStep, maxSlope, maxGap
            )

        @server.tool()
        async def canis_preview_viewport(
            session: str,
            sceneToken: str,
            preview: str,
            source: Literal["overhead", "eye"],
        ) -> Image:
            """Render proposed blockouts and terrain without applying edits. Layer colors are schematic."""
            return await self.call(
                "preview_viewport",
                session,
                sceneToken=sceneToken,
                preview=preview,
                source=source,
            )

        @server.tool()
        async def canis_raycast(
            session: str,
            sceneToken: str,
            origin: tuple[float, float, float],
            direction: tuple[float, float, float],
            distance: Annotated[float, Field(gt=0, le=100000)] = 100,
        ) -> dict[str, Any]:
            """Check actual Play collision from a world origin along a direction."""
            return await self.call(
                "raycast",
                session,
                sceneToken=sceneToken,
                origin=origin,
                direction=direction,
                distance=distance,
            )

        @server.tool()
        async def canis_validate_scene(
            session: str,
            sceneToken: str,
            offset: Annotated[int, Field(ge=0)] = 0,
            expectedRevision: int | None = None,
        ) -> dict[str, Any]:
            """Page dependency, managed reference, assigned material/model, terrain and registered signal checks. Continue with next offset and expectedRevision."""
            return await self.call(
                "validate_scene",
                session,
                sceneToken=sceneToken,
                offset=offset,
                expectedRevision=expectedRevision,
            )
