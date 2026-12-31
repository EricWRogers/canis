"""Play the clips of .glb models with shape keys in the OpenGL and WebGPU players and compare the pictures.

Run against a disposable project folder: the scenes and models are copied into its assets and removed afterwards.
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

import numpy as np
from PIL import Image

SCENE = """Environment:
  ClearColor: [0.35, 0.42, 0.5, 1]
  AmbientLight: [0.5, 0.52, 0.56, 1]
  AmbientLightIntensity: 1
  ShowColliders: false
Entities:
  - Entity: 1000000000000000001
    Name: Camera
    Tag: MainCamera
    Active: true
    Canis::Transform: {{active: true, position: {eye}, rotation: {turn}, scale: [1, 1, 1], parent: 0, children: []}}
    Canis::Camera: {{primary: true, fovDegrees: 40, nearClip: 0.05, farClip: 100}}
  - Entity: 1000000000000000002
    Name: Directional Light
    Tag: ""
    Active: true
    Canis::DirectionalLight: {{enabled: true, color: [1, 0.96, 0.9, 1], intensity: 1.5, direction: [-0.4, -1, -0.6]}}
  - Entity: 1000000000000000003
    Name: Figure
    Tag: ""
    Active: true
    Canis::Transform: {{active: true, position: [0, 0, 0], rotation: [0, 0, 0], scale: [1, 1, 1], parent: 0, children: []}}
    Canis::Material: {{color: [1, 1, 1, 1], skin: {skin}}}
    Canis::Model: {{color: [1, 1, 1, 1], castShadow: true, ModelAsset: {{path: "{model}"}}}}
    Canis::ModelAnimation: {{playAnimation: true, loop: true, animationSpeed: 1, animationTime: 0, animationIndex: 0}}
"""


def floats(doc, rest, index):
    accessor = doc["accessors"][index]
    view = doc["bufferViews"][accessor["bufferView"]]
    assert accessor["componentType"] == 5126 and accessor["type"] == "SCALAR"
    return np.frombuffer(rest, "<f4", accessor["count"], 8 + view.get("byteOffset", 0) + accessor.get("byteOffset", 0))


def prepared(data, keys=True):
    """The template's OpenGL shader draws no COLOR_0 and WebGPU does. That is not what is compared here."""
    size = struct.unpack("<I", data[12:16])[0]
    doc = json.loads(data[20:20 + size])
    for mesh in doc["meshes"]:
        for primitive in mesh["primitives"]:
            primitive["attributes"].pop("COLOR_0", None)
            if not keys:
                primitive.pop("targets", None)
        if not keys:
            mesh.pop("weights", None)
    if not keys:
        for clip in doc.get("animations", []):
            clip["channels"] = [c for c in clip["channels"] if c["target"]["path"] != "weights"]
    rest = bytearray(data[20 + size:])
    # Poses often hold one weight. Fade it in and out over two seconds, so that every picture has other offsets.
    faded = set()
    for clip in doc.get("animations", []):
        for channel in clip["channels"]:
            sampler = clip["samplers"][channel["sampler"]]
            if channel["target"]["path"] != "weights" or sampler["output"] in faded:
                continue
            assert sampler.get("interpolation", "LINEAR") != "CUBICSPLINE"
            faded.add(sampler["output"])
            times, weights = (floats(doc, rest, sampler[k]) for k in ("input", "output"))
            weights.reshape(len(times), -1)[:] *= (.5 - .5 * np.cos(np.pi * times + .6))[:, None]
    text = json.dumps(doc, separators=(",", ":")).encode()
    text += b" " * (-len(text) % 4)
    return struct.pack("<4sIIII", b"glTF", 2, 20 + len(text) + len(rest), len(text), 0x4E4F534A) + text + bytes(rest)


def play(player, project, scene, renderer, target, captures, step, extra):
    env = dict(os.environ, SDL_AUDIO_DRIVER="dummy", CANIS_RENDERER=renderer, CANIS_NO_HISTORY="1", **extra)
    env.pop("CANIS_EDITOR_RENDERER", None)
    cmd = [str(player), "--interactive-test", "--offscreen", "--launch-scene", scene, "--fixed-delta", "0.02",
           "--capture-dir", str(target)]
    lines = [json.dumps({"frames": step, "capture": f"{i:02d}"}) for i in range(captures)]
    lines.append(json.dumps({"stop": True}))
    log = target.with_suffix(".log")
    with log.open("w") as stream:
        subprocess.run(cmd, cwd=project, env=env, input="\n".join(lines) + "\n", text=True, stdout=stream,
                       stderr=subprocess.STDOUT, check=True, timeout=180)
    text = log.read_text(errors="replace")
    assert "Error:" not in text and "Validation" not in text, log
    frames = json.loads((target / "manifest.json").read_text())["frames"]
    return [Image.open(project / f["path"]).convert("RGB") for f in frames if f["label"] not in ("initial", "final")]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("player", type=Path)
    parser.add_argument("project", type=Path, help="Folder that holds assets and project_settings")
    parser.add_argument("output", type=Path)
    parser.add_argument("models", type=Path, nargs="+")
    parser.add_argument("--eye", default="[0.15, 0.95, 2.6]")
    parser.add_argument("--turn", default="[0, 0, 0]")
    parser.add_argument("--skin", default="[0, 0, 0, 0]", help="Depth, pores, oil and water of the skin, 0 to 1")
    parser.add_argument("--captures", type=int, default=4)
    parser.add_argument("--step", type=int, default=25, help="Frames between pictures")
    parser.add_argument("--limit", type=float, default=2, help="Percent of the figure's pixels that may differ")
    args = parser.parse_args()
    player, project = args.player.resolve(), args.project.resolve()
    args.output.mkdir(parents=True, exist_ok=True)
    output = Path(tempfile.mkdtemp(prefix="run-", dir=args.output.resolve()))
    print("Pictures in", output)
    failed = False
    for source in args.models:
        name = "shape-smoke-" + source.stem
        model = project / "assets" / (name + source.suffix)
        scene = project / "assets/scenes" / (name + ".scene")
        made = [model, scene, Path(str(model) + ".meta"), Path(str(scene) + ".meta")]
        model.write_bytes(prepared(source.read_bytes()))
        scene.write_text(SCENE.format(skin=args.skin, eye=args.eye, turn=args.turn, model="assets/" + model.name))
        try:
            shots = {}
            for renderer in ("opengl", "webgpu"):
                shots[renderer] = play(player, project, "assets/scenes/" + scene.name, renderer,
                                       output / f"{source.stem}-{renderer}", args.captures, args.step, {})
            # The same clip with the bones on the CPU: shape keys must not depend on the skinning path.
            shots["cpu"] = play(player, project, "assets/scenes/" + scene.name, "opengl",
                                output / f"{source.stem}-cpu", args.captures, args.step, {"CANIS_DISABLE_GPU_SKINNING": "1"})
            model.write_bytes(prepared(source.read_bytes(), keys=False))
            shots["plain"] = play(player, project, "assets/scenes/" + scene.name, "opengl",
                                  output / f"{source.stem}-plain", args.captures, args.step, {})
        finally:
            for path in made:
                path.unlink(missing_ok=True)
            # The engine writes the pictures inside a model next to it.
            shutil.rmtree(model.with_name(name + "_textures"), ignore_errors=True)
        moved = 0
        for i in range(args.captures):
            gl = np.asarray(shots["opengl"][i], float)
            figure = np.abs(gl - gl[2, 2]).max(2) > 12
            assert figure.mean() > .01, "The figure is not in the picture"
            row = [f"{source.stem} {i}"]
            for other in ("webgpu", "cpu"):
                off = np.abs(gl - np.asarray(shots[other][i], float)).max(2)
                share = 100 * (off > 24).sum() / figure.sum()
                failed |= share > args.limit
                row.append(f"{other}: {share:.2f}% off, mean {off[figure].mean():.2f}/255")
            shown = 100 * (np.abs(gl - np.asarray(shots["plain"][i], float)).max(2) > 24).sum() / figure.sum()
            moved = max(moved, shown)
            print("  ".join(row), f" keys change {shown:.2f}%")
        assert moved > 1, "The shape keys do not show in any picture"
        sheet = Image.new("RGB", (shots["opengl"][0].width * args.captures, shots["opengl"][0].height * 2))
        for y, renderer in enumerate(("opengl", "webgpu")):
            for x, shot in enumerate(shots[renderer]):
                sheet.paste(shot, (x * shot.width, y * shot.height))
        sheet.save(output / f"{source.stem}.png")
    raise SystemExit("The renderers draw another shape" if failed else 0)


if __name__ == "__main__":
    main()
