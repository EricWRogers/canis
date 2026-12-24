"""Run from a disposable desktop package with assets and project_settings."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

from PIL import Image, ImageChops, ImageStat


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("player", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--scene")
    parser.add_argument("--xr-fixture", type=Path, help="Linux CanisXRPlayerFixture module")
    parser.add_argument("--vulkan", action="store_true", help="Require direct XR and test BGRA and fallback")
    parser.add_argument("--require-resident", action="store_true",
                        help="Compare a resident-compatible XR scene against expanded geometry")
    args = parser.parse_args()
    if args.require_resident and not args.vulkan:
        parser.error("--require-resident requires --vulkan")
    if args.vulkan and not args.xr_fixture:
        parser.error("--vulkan requires --xr-fixture")
    player = args.player.resolve()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    # Preserve earlier evidence and require fresh captures on a repeated run.
    if any(output.iterdir()):
        output = Path(tempfile.mkdtemp(prefix="run-", dir=output))
    print("Capture directory", output)
    pose = output / "pose.yaml"
    pose.write_text("events: [{time: 0, vr: {head: {position: [0, 1.65, 6]}}}]\n")
    modes = {"desktop": [], "stereo": ["--vr-sim", "--input-script", str(pose)]}
    if args.xr_fixture:
        modes["openxr"] = ["--vr"]
        if args.vulkan:
            modes["openxr-bgra"] = ["--vr", "--vr-foveation", "fixed"]
            modes["openxr-off"] = ["--vr", "--vr-foveation", "off"]
            modes["openxr-dual"] = modes["openxr-off"]
            if args.require_resident:
                modes["openxr-expanded"] = modes["openxr-off"]
            modes["openxr-scaled"] = modes["openxr-off"]
            modes["openxr-rejected"] = ["--vr"]

    for name, flags in modes.items():
        env = dict(os.environ, SDL_AUDIO_DRIVER="dummy",
                   CANIS_VR_SIM_EYE_WIDTH="448", CANIS_VR_SIM_EYE_HEIGHT="360")
        for key in ("CANIS_RENDERER", "CANIS_EDITOR_RENDERER", "CANIS_TEST_XR_BGRA", "CANIS_TEST_XR_MISSING_EXTENSION"):
            env.pop(key, None)
        env.pop("CANIS_XR_TWO_PASS", None)
        env.pop("CANIS_WEBGPU_EXPANDED", None)
        if name == "openxr-expanded":
            env["CANIS_WEBGPU_EXPANDED"] = "1"
        env.pop("CANIS_VR_RENDER_PERCENT", None)
        if name == "openxr-scaled":
            env["CANIS_VR_RENDER_PERCENT"] = "75"
        if name == "openxr-dual":
            env["CANIS_XR_TWO_PASS"] = "1"
        if name.startswith("openxr"):
            env["LD_PRELOAD"] = str(args.xr_fixture.resolve(strict=True))
        if name == "openxr":
            env["CANIS_TEST_XR_BLINK"] = "1"
        if name == "openxr-bgra":
            env["CANIS_TEST_XR_BGRA"] = "1"
        if name == "openxr-rejected":
            env["CANIS_TEST_XR_MISSING_EXTENSION"] = "1"
        target = output / name
        cmd = [str(player), "--game-only", "--fixed-delta", "0.016", "--stop-at", "0.25",
               "--capture-final", "--capture-dir", str(target), *flags]
        if args.scene:
            cmd += ["--launch-scene", args.scene]
        log = output / (name + ".log")
        with log.open("w") as stream:
            subprocess.run(cmd, cwd=player.parent, env=env, stdout=stream,
                           stderr=subprocess.STDOUT, check=True, timeout=60)
        text = log.read_text(errors="replace")
        assert "WebGPU standalone player:" in text and "Error:" not in text, log
        result = json.loads((target / "manifest.json").read_text())
        assert result["exitCode"] == 0 and result["exitReason"] == "stop-time-reached", log
        capture = Path(result["frames"][-1]["path"]).resolve(strict=True)
        assert capture.parent == target and result["frames"][-1]["label"] == "final", log
        image = Image.open(capture).convert("RGB")
        assert max(ImageStat.Stat(image).stddev) > 2, "Blank desktop or mirror"
        if name == "openxr-rejected":
            assert "WebGPU device lacks required OpenXR Vulkan extensions" in text, log
            assert "XR fixture projections=0 releases=0 violations=0" in text, log
            assert "WebGPU XR eye" not in text, log
        elif name != "desktop":
            summary = re.search(r"VR summary: frames=(\d+) eyes=(\d+) skipped=(\d+)", text)
            assert summary and "WebGPU XR eye 1 submitted" in text, log
            frames, eyes, skipped = map(int, summary.groups())
            assert frames > 0 and eyes == frames * 2 and skipped == 0, log
            w, h = image.size
            left = image.crop((0, 0, w // 2, h))
            right = image.crop((w // 2, 0, w, h))
            assert min(max(ImageStat.Stat(eye).stddev) for eye in (left, right)) > 2, log
            assert ImageChops.difference(left, right).getbbox(), "Duplicate eyes"
            if name.startswith("openxr"):
                if args.vulkan:
                    assert "OpenXR direct WebGPU Vulkan session" in text, log
                    assert "WebGPU XR eye 1 submitted 1440x1600" in text, log
                    size = "1080x1200" if name == "openxr-scaled" else "1440x1600"
                    assert text.count("submitted 1440x1600 internal=" + size) == 2, log
                    assert not re.search(r"imported textures=[1-9]", text), log
                    if name in ("openxr-off", "openxr-dual", "openxr-expanded"):
                        assert "foveation: off" in text and "shading-rate attachments" not in text, log
                    elif "foveation: Vulkan" in text:
                        assert "shading-rate attachments=1" in text, log
                        assert ("OpenXR gaze foveation active" in text) == (name == "openxr"), log
                        assert ("restoring full rate" in text) == (name == "openxr"), log
                assert f"XR fixture projections={frames} releases={eyes} violations=0" in text, log
                if "OpenXR direct WebGPU Vulkan session" in text:
                    assert text.count("XR fixture verified Vulkan eye pixels") == 2, log
        if args.require_resident and name in ("openxr-off", "openxr-dual", "openxr-expanded"):
            assert ("WebGPU stereo resident meshes active" in text) == (name != "openxr-expanded"), log
        if name == "openxr-off":
            reference = image
        if name == "openxr-dual":
            assert "multiview right layer reused" not in text, log
        if name in ("openxr-dual", "openxr-expanded"):
            assert image.size == reference.size
            assert max(ImageStat.Stat(ImageChops.difference(reference, image)).mean) < 1, log
        print(name, image.size, "passed")


if __name__ == "__main__":
    main()
