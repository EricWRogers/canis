"""Replay validated input batches from a completed run using a trusted profile."""

import argparse
import asyncio
import json
from pathlib import Path

from canis_mcp.harness import Event, Inputs, Profile, Run


async def replay(profile: Profile, path: Path):
    if path.stat().st_size > 16 << 20:
        raise ValueError("Replay exceeds 16 MiB")
    with path.open(encoding="utf8") as stream:
        first = json.loads(next(stream))
        if (
            first["mode"] not in ("editor", "game", "vr-sim")
            or first["scene"] not in profile.scenes
        ):
            raise ValueError("Replay references an unknown mode or scene")
        seed = int(first["seed"])
        if not 0 <= seed <= 4294967295:
            raise ValueError("Invalid seed")
        run = Run(profile, first["scene"], first["mode"], seed)
        try:
            await run.execute(run.start, profile.startup_seconds)
            for line in stream:
                item = json.loads(line)
                if "input" in item:
                    command = item["input"]
                    if command.get("stop"):
                        result = await run.execute(run.end, profile.shutdown_seconds)
                        return {
                            "result": result,
                            "sameBinary": first["binarySha256"]
                            == run.meta["binarySha256"],
                            "sameScene": first.get("sceneSha256")
                            == run.meta["sceneSha256"],
                        }
                    frames = command.pop("frames")
                    if type(frames) is not int or not 1 <= frames <= 600:
                        raise ValueError("Invalid frame count")
                    command.pop("capture", None)
                    events = [
                        Event.model_validate(e) for e in command.pop("events", [])
                    ]
                    times = [e.time for e in events]
                    if (
                        len(times) > 256
                        or times != sorted(times)
                        or (times and times[-1] > (frames - 1) / 60)
                    ):
                        raise ValueError("Invalid replay events")
                    data = Inputs.model_validate(command).model_dump(exclude_none=True)
                    data.update(
                        frames=frames,
                        capture=f"frame_{run.frame + frames}",
                        events=[e.model_dump(exclude_none=True) for e in events],
                    )
                    await run.execute(run.step, profile.step_seconds, data)
                if "observation" in item and item["observation"]["frame"] != run.frame:
                    raise ValueError("Unexpected replay frame")
            raise ValueError("Missing stop command")
        finally:
            await run.cleanup()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--profile", type=Path, required=True)
    parser.add_argument("replay", type=Path)
    args = parser.parse_args()
    print(
        json.dumps(
            asyncio.run(replay(Profile.load(args.profile), args.replay)), indent=2
        )
    )
