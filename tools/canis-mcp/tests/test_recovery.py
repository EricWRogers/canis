import json

import pytest

from canis_mcp.recovery import restore


@pytest.mark.parametrize("interrupted_after", range(4))
def test_interruption(tmp_path, interrupted_after):
    root = tmp_path / "user_settings/mcp/recovery"
    root.mkdir(parents=True)
    (tmp_path / "assets").mkdir()
    journal = []
    for i, name in enumerate(
        ("assets/new.terrain", "assets/new.terrain.meta", "assets/old.scene")
    ):
        journal.append({"file": name, "existing": i == 2})
        if i == 2:
            (root / "2.old").write_bytes(b"original")
            (tmp_path / name).write_bytes(b"original")
        (root / f"{i}.next").write_bytes(b"new")
        if i < interrupted_after:
            (tmp_path / name).write_bytes(b"new")
    path = root / "journal.json"
    path.write_text(json.dumps(journal))
    assert len(restore(tmp_path)) == 3 and path.exists()
    if interrupted_after == 3:
        (tmp_path / name).unlink()
        with pytest.raises(ValueError, match="External deletion"):
            restore(tmp_path, True)
        (tmp_path / name).write_bytes(b"user edit")
        with pytest.raises(ValueError, match="External"):
            restore(tmp_path, True)
        assert (tmp_path / "assets/new.terrain").exists()
        (tmp_path / name).write_bytes(b"new")
    path.write_text(json.dumps([{"file": "../outside.scene", "existing": False}]))
    with pytest.raises(ValueError, match="Unsafe"):
        restore(tmp_path, True)
    path.write_text(json.dumps(journal))
    restore(tmp_path, True)
    assert not root.exists() and (tmp_path / name).read_bytes() == b"original"
    assert len(list((tmp_path / "assets").iterdir())) == 1
