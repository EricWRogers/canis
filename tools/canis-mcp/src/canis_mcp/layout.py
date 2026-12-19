"""Expand level-design operations into native, editable blockouts."""

import itertools
import math
from typing import Annotated, Literal

from pydantic import Field

from canis_mcp.harness import FiniteFloat, Strict

Length = Annotated[float, Field(gt=0.001, le=10000)]


class Layout(Strict):
    op: Literal["blockout.layout"]
    kind: Literal["room", "corridor", "doorway", "platform", "stairs"]
    alias: str = Field(min_length=1, max_length=46)
    name: str = Field(min_length=1, max_length=96)
    position: tuple[FiniteFloat, FiniteFloat, FiniteFloat]
    size: tuple[Length, Length, Length]
    thickness: Length = 0.2
    door: tuple[Length, Length] = (1.4, 2.3)
    steps: int = Field(default=8, ge=1, le=64)

    def parts(self):
        w, h, d = self.size
        x, y, z = self.position
        t = self.thickness

        def box(key, center, size, shape="box"):
            return {
                "op": "blockout.create",
                "alias": self.alias + "-" + key,
                "name": self.name + " " + key,
                "shape": shape,
                "position": center,
                "size": size,
                "steps": self.steps,
            }

        if self.kind in ("stairs", "platform"):
            yield box(
                self.kind,
                [x, y, z],
                self.size,
                "stairs" if self.kind == "stairs" else "box",
            )
            return
        if self.kind != "doorway":
            yield box("floor", [x, y - t, z], [w + 2 * t, t, d])
            for side, sign in [("west", -1), ("east", 1)]:
                yield box(side, [x + sign * (w + t) / 2, y, z], [t, h, d])
            if self.kind == "corridor":
                return
            yield box("back", [x, y, z + (d + t) / 2], [w + 2 * t, h, t])
            z -= (d + t) / 2
            w += 2 * t
        width, height = self.door
        if width >= w or height >= h:
            raise ValueError("Doorway must fit within the wall")
        flank = (w - width) / 2
        for side, sign in [("left", -1), ("right", 1)]:
            yield box(side, [x + sign * (width + flank) / 2, y, z], [flank, h, t])
        yield box("lintel", [x, y + height, z], [width, h - height, t])


def expand(operations):
    parts = []
    for op in operations:
        if op.get("op") == "blockout.layout":
            parts.extend(Layout.model_validate(op).parts())
        elif op.get("op") in ("terrain.paint", "terrain.sculpt"):
            parts.append(brush(op))
        else:
            parts.append(op)
        if len(parts) > 128:
            raise ValueError("Expanded batch exceeds 128 operations")
    return parts


def check(operations, width, height, step, slope, gap=None):
    issues = []
    boxes = []

    def compare(alias, kind, value, limit, maximum=False):
        if value > limit if maximum else value < limit:
            issues.append(
                {"alias": alias, "issue": kind, "measured": value, "limit": limit}
            )

    for op in operations:
        if op.get("op") == "blockout.layout":
            layout = Layout.model_validate(op)
            if layout.kind in ("room", "doorway"):
                compare(layout.alias, "door width", layout.door[0], width)
                compare(layout.alias, "headroom", layout.door[1], height)
            if layout.kind == "corridor":
                compare(layout.alias, "corridor width", layout.size[0], width)
    for item in expand(operations):
        if item.get("op") != "blockout.create":
            raise ValueError("Check accepts proposed layouts and primitives only")
        alias = item["alias"]
        dims = item.get("size", [1, 1, 1])
        shape = item.get("shape", "box")
        if shape == "stairs":
            compare(alias, "step height", dims[1] / item.get("steps", 6), step, True)
        if shape == "ramp":
            compare(
                alias,
                "slope degrees",
                math.degrees(math.atan2(dims[1], dims[2])),
                slope,
                True,
            )
        if any(item.get("rotationDegrees", [])):
            issues.append({"alias": alias, "issue": "rotated bounds not evaluated"})
            continue
        center = list(item.get("position", [0, 0, 0]))
        center[1] += dims[1] / 2
        for other, pos, size in boxes:
            overlap = [
                (dims[k] + size[k]) / 2 - abs(center[k] - pos[k]) for k in range(3)
            ]
            if (
                gap is not None
                and abs(center[1] + dims[1] / 2 - pos[1] - size[1] / 2) <= step
            ):
                for axis, side in [(0, 2), (2, 0)]:
                    if overlap[side] >= width and gap < -overlap[axis] <= width:
                        issues.append(
                            {
                                "alias": alias,
                                "other": other,
                                "issue": "surface gap",
                                "measured": -overlap[axis],
                                "limit": gap,
                            }
                        )
            if min(overlap) > 1e-5:
                issues.append(
                    {
                        "alias": alias,
                        "other": other,
                        "issue": "bounding boxes overlap",
                        "overlap": overlap,
                    }
                )
        boxes.append((alias, center, dims))
    return {
        "count": len(boxes),
        "warnings": issues,
        "method": "Proposed dimensions and axis-aligned bounds. Confirm traversal in Play.",
    }


class Region(Strict):
    """Regular XZ grid with inclusive endpoints, sampled in row-major order."""

    minimum: tuple[FiniteFloat, FiniteFloat]
    maximum: tuple[FiniteFloat, FiniteFloat]
    columns: int = Field(ge=2, le=256)
    rows: int = Field(ge=2, le=256)

    def points(self, limit=512):
        if self.columns * self.rows > limit or any(
            a >= b for a, b in zip(self.minimum, self.maximum)
        ):
            raise ValueError("Invalid terrain region or sample limit exceeded")
        x, z = self.minimum
        return [
            (
                x + (self.maximum[0] - x) * i / (self.columns - 1),
                z + (self.maximum[1] - z) * j / (self.rows - 1),
            )
            for j in range(self.rows)
            for i in range(self.columns)
        ]


def brush(op):
    op = dict(op)
    if "region" in op:
        if "path" in op or "spacing" in op:
            raise ValueError("Use a brush path or a region")
        op["path"] = [
            [x, 0, z] for x, z in Region.model_validate(op.pop("region")).points(256)
        ]
    elif "spacing" in op:
        spacing = float(op.pop("spacing"))
        path = op["path"]
        if not 0.01 <= spacing <= 1024 or not 1 <= len(path) <= 256:
            raise ValueError("Invalid brush spacing or path")
        points = [path[0]]
        for a, b in itertools.pairwise(path):
            steps = max(1, math.ceil(math.dist(a, b) / spacing))
            if steps + len(points) > 256:
                raise ValueError("Brush path exceeds 256 samples")
            points.extend(
                [
                    [v + (w - v) * i / steps for v, w in zip(a, b)]
                    for i in range(1, steps + 1)
                ]
            )
        op["path"] = points
    return op
