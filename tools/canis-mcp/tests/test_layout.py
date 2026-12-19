import pytest

from canis_mcp.layout import check, expand


def test_room():
    room = {
        "op": "blockout.layout",
        "kind": "room",
        "alias": "a",
        "name": "Court",
        "position": [0, 0, 0],
        "size": [10, 3, 12],
    }
    parts = expand([room])
    assert len({p["alias"] for p in parts}) == 7
    assert not check([room], 1, 2, 0.3, 35)["warnings"]
    room["door"] = [0.5, 1.9]
    assert {w["issue"] for w in check([room], 1, 2, 0.3, 35)["warnings"]} == {
        "door width",
        "headroom",
    }
    with pytest.raises(ValueError):
        expand([room] * 25)


def test_region_and_spacing():
    brush = {"op": "terrain.paint", "path": [[1, 0, 0], [4, 0, 0]], "spacing": 1}
    assert expand([brush])[0]["path"][1:3] == [[2, 0, 0], [3, 0, 0]]
    with pytest.raises(ValueError):
        expand([{**brush, "spacing": 0.01}])
    region = {"minimum": [1, 1], "maximum": [2, 2], "columns": 2, "rows": 2}
    assert expand([{"op": "terrain.sculpt", "region": region}])[0]["path"] == [
        [1, 0, 1],
        [2, 0, 1],
        [1, 0, 2],
        [2, 0, 2],
    ]
    boxes = [
        {"op": "blockout.create", "position": [x, 0, 0], "alias": str(x)}
        for x in (0, 1.2)
    ]
    assert check(boxes, 1, 2, 0.3, 35, 0.1)["warnings"][0]["issue"] == "surface gap"
