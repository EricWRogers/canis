# Canis Engine Guide

This document is a practical overview of how the engine in this repository is structured today. It is meant to help with day-to-day development, onboarding, and future refactors.

## What This Repository Builds

The project is split into three main outputs:

- `CanisEngine`: the engine shared library in `canis/`
- `GameCode`: the gameplay shared library in `game/`
- `c-engine`: the executable that boots the engine and loads `GameCode`

At runtime the executable starts the engine, loads assets and project settings, then loads the game shared library and calls its exported init/update/shutdown functions.

Project Settings → Project includes editable `game version` and `asset version`
strings. They are stored as `gameVersion` and `assetVersion` in
`project_settings/project.canis` and default to `0.0.0` for older projects.
Game UI can read them through `Canis::GetProjectConfig()`. Saving in the editor
also updates the workspace settings used for builds and packaged releases.

## Repository Layout

```text
.
├── canis/              # Engine code
│   ├── include/Canis/  # Public engine headers
│   └── src/            # Engine implementation
├── game/               # Game-specific scripts and gameplay code
│   ├── include/
│   └── src/
├── project/            # Runtime output folder, assets, and project settings
│   ├── assets/
│   └── project_settings/
├── external/           # Third-party dependencies
└── docs/               # Project documentation
```

## Build And Run

From the repository root:

```bash
cmake -S . -B build
cmake --build build -j4
./project/c-engine
```

Notes:

- The executable is written to `project/c-engine`
- Shared libraries are written next to it in `project/`
- The engine expects to find `assets/` at runtime and already contains logic to normalize the working directory so running from the repo root works

## Runtime Flow

The startup path currently looks like this:

1. `Canis::App::Run()` starts the engine
2. The working directory is normalized so `assets/` can be found
3. Asset meta files are discovered under `project/assets/`
4. Core engine systems and built-in components are registered
5. `GameCode` is loaded as a shared library
6. The main scene is loaded from `assets/scenes/roll_a_ball.scene`
7. The frame loop updates input, scene systems, scripts, and rendering

`App::LoadScene()` queues a scene change. The engine applies it at the next
frame boundary, before the game tick. During play, the new scene runs `Ready()`
and its first update before rendering; a load requested during an update leaves
the current scene in place for the remainder of that frame.

Important engine entry points:

- `canis/include/Canis/App.hpp`
- `canis/src/App.cpp`
- `canis/include/Canis/Scene.hpp`
- `canis/src/Scene.cpp`

## Core Concepts

### App

`Canis::App` owns the main `Scene`, the script registry, timing information, and editor integration.

Responsibilities:

- bootstraps the engine
- registers built-in components and inspector behavior
- manages the script/component registry
- loads the gameplay shared library
- runs the main loop

### Scene

`Canis::Scene` is the runtime world container.

Responsibilities:

- owns the `entt::registry`
- owns the engine `Entity` objects
- creates and updates systems
- loads and saves YAML scene files
- routes physics raycasts and `RaycastAll` queries
- handles deferred entity ready/destroy behavior

The current built-in systems are created in `Scene::LoadSceneNode()`:

- `MeshRenderer3DSystem`
- `SpriteRenderer2DSystem`
- `ModelAnimation3DSystem`
- `SpriteAnimationSystem`
- `JoltPhysics3DSystem`

### Entity

`Canis::Entity` is a lightweight wrapper around an `entt::entity` handle plus engine-facing metadata:

- runtime handle via `GetHandle()`
- `id`
- `name`
- `tag`
- `uuid`
- `active`
- `scene`

It exposes the main ECS helper API:

- `AddComponent<T>()`
- `AddOrReplaceComponent<T>()`
- `HasComponent<T>()`
- `HasComponents<T...>()`
- `GetComponent<T>()`
- `RemoveComponent<T>()`

Current behavior to be aware of:

- `scene` is a reference, not a nullable pointer
- `GetHandle()` returns the underlying `entt::entity`
- non-const `GetComponent<T>()` returns a reference
- non-const `GetComponent<T>()` auto-adds the component if it is missing
- const `GetComponent<T>()` throws if the component is missing

Identity in the current engine is split three ways:

- `entt::entity`: runtime ECS handle used to address data in the `entt` registry
- `Entity::id`: current scene slot index used by some legacy scene management code
- `UUID`: persistent identity used for serialization and saved references

As a rule of thumb:

- use `GetHandle()` when you need the ECS handle
- use `UUID` for saved or cross-scene references
- avoid introducing new gameplay logic that depends on `Entity::id` unless you are working directly with the existing scene container behavior

### Components

Components are plain structs stored in the `entt` registry. Most engine components also expose:

- `static constexpr const char *ScriptName`
- `Create()`
- `Entity *entity`

Examples of built-in components:

- 2D: `RectLayout`, `Sprite2D`, `Text`, `Camera2D`, `SpriteAnimation`
- 3D: `Transform`, `Camera`, `Model`, `ModelAnimation`
- Physics: `Rigidbody`, `BoxCollider`, `SphereCollider`, `CapsuleCollider`
- Lighting: `DirectionalLight`, `PointLight`
- Rendering/materials: `Material`

`RectTransform.opacity` multiplies sprite and text alpha throughout its UI subtree.
It defaults to 1. Put foreground widgets under a rect and animate that rect's
opacity to fade them together; keep the background under a separate parent.
This rendering multiplier leaves `UIButton` hover, pressed, and disabled colors
intact. Opacity does not change focus or pointer interaction.

`UIInteractionSystem::HitTest(entity)` queries a widget under the current scene
pointer using its own `RectTransform`, including canvas scaling, rotation, and
visibility. It also works for passive panels and disabled controls,
which can still block world clicks or show tooltips. `Pick(entities)` returns
the frontmost hit entity using the UI render mode's depth order. Native controls
use the same geometry and priority rules; games only map the result to their
own card slots or actions.

### Painting terrain in a 2D tilemap

Select an entity with `Canis::TileMap2D` in the 2D Scene and enable **Paint in 2D Scene**.
Drag a `.tileterrain` asset onto **Terrain rules**, turn on **Auto Paint**, and drag to lay ground.
Shift-drag to erase. The brush updates the surrounding terrain as you edit. Click an atlas
tile to switch back to painting individual tiles.

A `.tileterrain` file describes one connected terrain in an atlas. This example uses four
8×8 tiles in a row for a horizontal platform.

```yaml
name: Platform
tileSize: 8
atlasColumns: 4
atlasRows: 1
fallbackTile: 1
rules:
  - {mask: 16, tile: 1} # isolated
  - {mask: 48, tile: 2} # neighbor on the right
  - {mask: 56, tile: 3} # neighbors on both sides
  - {mask: 24, tile: 4} # neighbor on the left
```

Tile IDs start at 1 in the atlas's top-left corner and increase across each row. The mask
adds the values of connected cells in this grid. The center always contributes 16.
A diagonal counts only when both adjacent sides also connect.

```text
 1 (NW)      2 (N)       4 (NE)
 8 (W)      16 (center) 32 (E)
64 (SW)    128 (S)     256 (SE)
```

Add rules with the same mask for alternate artwork. A missing pattern uses `fallbackTile`.
Atlas tiles outside the rule set can serve as hand-placed details alongside the ground.
Scripts can edit the same grid with `PaintTerrain(column, row)`, pass `true` as the third
argument to erase, or use `SetCell(column, row, tile)` to set a specific atlas ID.

### Scripts

Gameplay code derives from `Canis::ScriptableEntity`.

Lifecycle hooks:

- `Create()`
- `Ready()`
- `Update(float dt)`
- `Destroy()`

Scripts live on `Entity` objects rather than as `entt` components. They are attached, stored, and updated through the engine's script registry.

## Registering Scripts And Inspector Properties

The engine uses `ScriptConf` plus a small macro layer to register scripts and component inspectors.

Useful helpers in `canis/include/Canis/ConfigHelper.hpp`:

- `REGISTER_PROPERTY`
- `DEFAULT_CONFIG_AND_REQUIRED`
- `DEFAULT_DRAW_INSPECTOR`
- `DEFAULT_UNREGISTER_SCRIPT`

A typical gameplay script registration looks like this:

```cpp
namespace MyGame
{
    ScriptConf conf = {};

    void RegisterMyScript(Canis::App& app)
    {
        REGISTER_PROPERTY(conf, MyGame::MyScript, speed);
        REGISTER_PROPERTY(conf, MyGame::MyScript, jumpForce);

        DEFAULT_CONFIG_AND_REQUIRED(conf, MyGame::MyScript, Canis::Transform, Canis::Rigidbody);

        conf.DEFAULT_DRAW_INSPECTOR(MyGame::MyScript,
            ImGui::Text("Example debug info");
        );

        app.RegisterScript(conf);
    }
}
```

What this gives you:

- scene serialization for the registered properties
- editor inspector drawing for those properties
- automatic required-script/component setup
- runtime construction through the shared registry

## Scene Serialization

Scenes are YAML files stored under `project/assets/scenes/`.

The engine saves and loads:

- environment settings
- entities
- components
- registered script properties

Built-in component save/load logic is registered in `App::RegisterDefaults()`. Custom gameplay scripts rely on the property registry and script config system.

Asset references increasingly prefer UUID-based serialization, with some legacy path fallback still supported in the loader for older scene data.

## Assets And Meta Files

Assets are discovered by scanning `assets/` for metadata. The `AssetManager` keeps mappings between:

- runtime asset IDs
- source paths
- UUIDs

Common asset types include:

- textures
- text/font assets
- sprite animations
- models
- materials
- skyboxes

The important practical detail is that scene and component data should prefer UUIDs when possible so assets can move without breaking references.

## Physics

Physics is backed by Jolt through `JoltPhysics3DSystem`.

### Rigidbody And Colliders

Physics-related components:

- `Rigidbody`
- `BoxCollider`
- `SphereCollider`
- `CapsuleCollider`

`Rigidbody` exposes a Godot-style filtering model:

- `layer`
- `mask`

Both are `Canis::Mask`, which is a lightweight wrapper over `u32`.

In the editor, `Mask` is drawn as a 32-bit toggle grid so collision filtering can be edited visually instead of as raw integers.

### Combined Static Meshes And Vehicles

Add `Canis::CombineMeshCollider` to a parent with `Transform`. It gathers rigid
descendant `Model` geometry into one static Jolt mesh, without requiring a
`Rigidbody` on the parent or child tile colliders. Nested combined colliders,
animated/deforming models and non-static rigidbody subtrees are excluded. Static
child rigidbodies are suppressed while their ancestor combined collider is active.
Native raycasts and contact events identify the combined parent.

The cooked shape is cached. Child transforms, active state, hierarchy, model/node
selection, geometry revisions and parent scale invalidate it; moving the parent
updates the body's pose. `weldDistance` quantizes vertices to align touching tile
edges (default 1 mm), and mirrored transforms preserve triangle winding. The
Inspector exposes friction, welding, an explicit rebuild button and build/model/
triangle counters. Empty collections keep no body and do not rebuild each frame.
Edit mode cooks this same cached static geometry after authoring pose evaluation,
so the counters, native ground queries and rebuild button work before Play.
This preview never steps simulation or initializes dynamic bodies or vehicle
constraints. Removing or disabling the combined collider removes its preview body.
Group connected static ground in bounded regions for large worlds; one enormous
body reduces broadphase granularity even though Jolt still uses the mesh's triangle tree.

`Canis::WheeledVehicle` attaches a native four-wheel constraint to a dynamic
`Rigidbody` with a chassis collider. Local **−Z** is forward. Assign wheel entities
in front-left, front-right, rear-left, rear-right order; they should be children of
the chassis with unit scale. Wheel radius/width, track width, wheelbase, suspension,
steering, rear steering ratio and engine torque are editable. The constraint drives
both axles and casts cylinders for wheel contact. Runtime `throttle`, `steering`,
`brake` and `handbrake` inputs control it; `groundedWheels` and `speed` report results.
The system updates wheel transforms and removes constraints/listeners before a
body is rebuilt, the component is removed or the scene is unloaded.

The vehicle Inspector groups power/brakes, steering/grip, suspension and wheel
geometry, with units in hover help. `engineMaxRPM`, `brakeTorque`,
`handbrakeTorque`, `longitudinalGrip`, `lateralGrip` and `antiRollStiffness` are
serialized alongside the original dimensions and spring settings. Handling edits
update owned Jolt wheel settings between simulation steps, preserving engine RPM
and wheel angular velocity; wheel dimensions/placement/travel rebuild the constraint.
`throttleResponse` and `steeringResponse` are exponential response rates per second
(0 = instantaneous). `highSpeedSteeringRatio` fades steering authority from full
at rest to that fraction at `steeringFadeSpeedKph`. Braking cancels smoothed throttle
immediately. Runtime applied-input telemetry and constraint build count help tune
and verify these changes.

`WheeledVehicle::centerOfMass` is an optional descendant `Entity` with a
`Transform`. Its origin specifies the absolute mass centre in chassis space,
including nested transforms and the body's scale. Jolt's `OffsetCenterOfMassShape`
shifts mass/inertia while leaving collider geometry and the model origin fixed.
An empty, deleted, non-Transform or non-descendant reference uses the automatic
shape centre. Reference/marker edits invalidate the body settings and rebuild the
body/vehicle constraint; ordinary vehicle translation and rotation reuse the body.
`effectiveCenterOfMass` reports Jolt's actual local centre during simulation.

`CanisRenderOptimizationTests` verifies seam queries, cache reuse, inactive/empty
ground, hot-replaced geometry, transformed/mirrored parents, suspension, forward
driving, steering and cleanup.

### Skinned pose buffers

CPU-skinned models retain GPU vertex buffers for each pose instead of replacing
one shared model buffer on every shadow/color draw. A skin revision changes only
when the CPU pose changes; unchanged/frozen poses reuse their buffers across
frames and passes. Copied poses share their cache until an edit detaches it.
Deleting a pose releases its buffers; freeing/reloading model geometry invalidates
all retained pose caches. Identical full external matrices skip redundant skinning,
and ragdoll matrices are synchronized only when physics actually steps.

Render metrics expose `skin_upload_bytes` and `skin_cache_hits`. Set
`CANIS_DISABLE_SKIN_CACHE=1` to benchmark the previous per-draw upload path.
Native GPU tests check separate-character pixel isolation, frozen reuse, copy edits,
changed-pose uploads and model reload cleanup.

### Shape keys

A glTF model's morph targets are its shape keys. Clips animate them, and blends and layers mix them like bones. A script
sets one with `animation.SetShapeKey("smile", .4f)` on `Canis::ModelAnimation`, for every mesh with a key of that name, and gives
them back to the clip with `ClearShapeKeys()`. The active keys are added up once on the CPU when a weight changes, so a held
shape costs nothing per frame. Models may have up to 128 keys.

### Detail by distance for figures

A skinned primitive may list shorter triangle lists over its own vertices in its extras:

```json
"canisDetails": [{"error": 0.001, "indices": 41}, {"error": 0.006, "indices": 42}, {"error": 0.04}]
```

`error` is how far the surface may be off, in metres, growing from entry to entry. An entry without indices draws nothing. The
renderer takes the shortest list that stays within one pixel for this view, and within three for shadows. Skin weights, shape
keys and pose stay the same, so one model serves every distance. From further away, a change of a shape key is only sent when
it could show. A `Canis::LODGroup` changes the choice with its bias, and turns it off with level 0. `CANIS_DISABLE_LOD=1` turns
it off everywhere. Canis Assets writes these lists.

### Living skin

The parts of a model whose material is named `human_skin`, `human_lips` or `human_face...` are lit as living skin, and the
other `human_...` parts, such as cloth, hair and eyes, shine by the roughness map of the model. This needs no setting. To change
it, write `skin: [depth, pores, oil, water]` in `Canis::Material`, each 0 to 1. All zero is the plain material, and so is a
`materialId` that replaces the whole surface. A skin depth below 0.034 counts as none. In OpenGL the project's `model3d.vs`,
`model3d.fs` and `postprocess_ssao.fs` need the changes in `model3d-skin.patch`.

`human_hair` with a `_CANIS_GROOM` attribute, as Canis Assets writes it, is drawn as locks: fibres with their own tone, two lobes
of shine along them, and ends that stop one by one. It covers a part of a pixel by leaving some of its samples alone, so it needs
no sorting. With `antiAliasing` at 1 the same hair is cut off hard.

`GroundLight: [r, g, b]` in a scene's `Environment` is the light that sunlit sand, water or paving throws back up. It reaches
surfaces that face down. For the contact shadow where a body rests on something, set `ssaoDistance` in the settings of the SSAO
pass: its reach in metres, about 0.16 for people. That shade takes on the colour of the surface and spares what the sun lights. At
0 the pass keeps its older look, with `ssaoRadius` in pixels.

### Smooth edges

`GetGraphicsSettings().antiAliasing` is the number of samples a pixel has at the edges of solid things: 4 on the desktop, 1 on the
web. 2 is cheaper in OpenGL; WebGPU has only 1 and 4. `CANIS_ANTI_ALIASING` sets it from outside. The samples are joined right after
the sky, so blended things, effects and soft particles work on an ordinary picture. Views in the editor, reflection probes and VR
have one sample.

### Animated Ragdolls

`Canis::Ragdoll` requires Transform, Model and ModelAnimation. Its `definitionPath`
points to JSON/YAML with a `parts` sequence of bone names, preceding parent indices,
lengths, radii and masses. Set `active` and initial linear/angular velocity to
instantiate Jolt capsule bodies with swing/twist joints at the current animated
pose. The component suppresses the ordinary owner body while active. Parent/child
and initially overlapping limbs do not collide; ECS layer/mask filtering remains
effective independently of Jolt's limb collision groups. Queries retain the owner
entity, and body counters include all ragdoll parts.

After stepping, native joint poses drive ModelAnimation's external local matrices,
so the original skinned model follows the physical limbs. Disabling/removing the
component, deleting its owner or unloading the scene removes bodies/constraints
and pose overrides. Set `freezePoseOnDisable` before setting `active = false` to
retain the final bone/skin matrices and stop clip playback while removing all
ragdoll collisions and constraints. The Inspector reports body count and
simulation status.
`NativeRagdollLifecycle` checks inherited velocity, ground contact, query ownership
and frozen-pose cleanup/reactivation without depending on private test assets. Imported glTF image URIs
are decoded before resolving external base-colour/normal/emissive files.

### Trigger-Style Behavior

Jolt sensors are exposed through `Rigidbody::isSensor`.

Runtime collider overlap state is currently available through public vectors on collider components:

- `entered`
- `stayed`
- `exited`

That gives scripts a simple polling-based way to react to overlap events.

### Raycasts

The scene currently exposes two physics query entry points:

- `Scene::Raycast(...)`
- `Scene::RaycastAll(...)`

Current hit data includes:

- hit entity
- hit point
- hit normal
- hit distance
- hit fraction

Both queries accept a mask so gameplay code can limit what a query sees.

Behavior:

- `Raycast(...)` returns the nearest valid hit
- `RaycastAll(...)` returns a `std::vector<RaycastHit>`
- `RaycastAll(...)` results are sorted nearest to farthest

Typical usage:

```cpp
Canis::RaycastHit hit;
if (entity.scene.Raycast(origin, direction, hit, 10.0f, groundMask))
{
    // use hit.entity, hit.point, hit.normal, etc.
}

std::vector<Canis::RaycastHit> hits =
    entity.scene.RaycastAll(origin, direction, 10.0f, groundMask);
```

## GameCode Shared Library

Gameplay code is compiled into `GameCode`, a shared library loaded at runtime by the engine.

Current exported function pattern:

- `GameInit`
- `GameUpdate`
- `GameShutdown`

The helper wrapper lives in `canis/include/Canis/GameCodeObject.hpp`.

There is a reload helper path in the codebase, but the automatic file-watching call is currently commented out in `App::Run()`. It is best to think of the shared-library split as the current architecture, not as fully polished hot reload.

## Editor Notes

The engine is compiled with editor support enabled in this repository.

The editor integration currently provides:

- inspector drawing for registered scripts and built-in components
- runtime/editor window mode support through project config
- editor camera overrides on the scene
- multiple scene tabs with per-tab working snapshots and undo/redo history
- a scene-local viewport toolbar below the scene tabs
- system timing collection for update and render systems

In Assets, click to select one asset, Shift-click to select a range in the
displayed order, or Ctrl-click (Cmd-click on macOS) to add/remove individual
assets. Shift keeps the original anchor when extending a range in either
direction; Ctrl+Shift adds a range to the current selection. Search results and
filters determine which assets are included.

### Editing C++ and C# scripts

Double-click a file in **Scripts**. The status bar identifies the language
service. C++ uses clangd and C# uses Roslyn when managed scripting is enabled.
**Local words** means suggestions come from identifiers in the open file.
Semantic navigation needs the corresponding language service.

- Type a prefix or press **Ctrl+Space** to see suggestions at the caret.
  Use the arrow keys and **Tab** or **Enter** to accept. **Esc** dismisses
  the list. Member access also triggers suggestions, including C++ `->` and `::`.
- Open **Symbols** with **Ctrl+Shift+O**. Right-click an identifier for
  navigation, or use **F12** for its definition and **Shift+F12** for references.
  **Alt+O** switches between a paired C++ header and source file.
- Open **Problems** with **Ctrl+Shift+M** to see live and build diagnostics.
  Filter by file or message, restrict the list to errors or the current file,
  and select a result to jump to its location. Hover for the full message.
- **Ctrl+S** saves the current file. **Ctrl+Shift+S** saves all open files.
  **Build** saves all files and requests a build and reload for the active language.

#### Formatting and suggested fixes

Use **Format** or **Alt+Shift+F** to format the open buffer. C++ uses clangd
and its clang-format configuration. C# uses Roslyn in managed builds. Review
the edits before saving. Switching documents or editing while a request is
running discards the pending result.

Hover an underline for the diagnostic. Click its gutter marker or press
**Ctrl+.** on the line to see available fixes. C++ supports single-file
edits supplied by clangd. C# offers missing semicolons and removal of unused
using directives. Build output alone provides locations without fixes.

#### Script errors in Canis Console

Search for `[Script]` to see live issues from open buffers or `[Build]` to
see compiler messages from the last build. A matching issue from both
sources appears once with both labels. Select a row to open its file
at the reported line and column in **Script Editor**. Editing a buffer
retires its old live diagnostics. The next analysis supplies current ones.
**Clear Logs** clears log history. Active diagnostics remain until the
source is fixed or a new build supersedes them.

#### Attaching to Play

In DListers, configure and build the **managed-debug** preset for C++ symbols,
C# scripting and Roslyn. It uses the .NET 10 SDK. From the project root run
`cmake --preset managed-debug` followed by `cmake --build --preset managed-debug`.
The existing desktop presets share the output directory, so rebuild this
preset if a different build has replaced the editor. Keep `CanisPlayDebugger`
beside the executable. Use GDB with DAP support for native code or
`netcoredbg` on PATH for managed code.

1. Save and build your scripts. Click a line number or press **F9** to
   set a breakpoint on an executable statement.
2. Start **Play**. In **Script Editor → Debug**, check **C# / NetCoreDbg**
   for managed scripts or leave it unchecked for C++. Select **Attach to Play**.
3. Use the **Play Debugger** window to inspect the highlighted source line,
   **Locals**, and **Watches**. Enter an expression and press Enter to
   evaluate it. Expressions can have side effects. A native breakpoint can
   suspend the entire editor, so keep this window accessible.
4. Press **F10** to step over or **F5** to continue. **Detach** releases the
   editor and leaves Play running. Stop Play to end the session. Detach
   before changing adapters or rebuilding a loaded library.

The companion receives breakpoints from the editor and copies watches on
attachment. Watches added in the companion are local to that session.
On Linux, native attachment grants tracing permission to the companion
process and its debugger only for the session. No system setting is changed.

#### Debugging a separate program

1. Build a debug target with matching source and symbols. Install GDB with
   Python and DAP support for C++, or put `netcoredbg` on PATH for C#.
2. Click a line number or press **F9** to toggle a breakpoint. Open **Debug**.
   Select **C# / NetCoreDbg** for managed code. Enter the path to the native
   executable or runnable .NET application DLL and choose **Launch**.
3. At a stop, the editor opens the top frame's source and highlights its line.
   Inspect **Locals** or enter an expression in **Watches** and press Enter.
   Watch expressions run in the target and may have side effects.
4. **Step over** advances a statement. **Continue** resumes execution.
   **Stop** ends the launched process.

The debugger runs a separate target in the program's directory without
arguments. For game scripts use a built player that loads the scripts.
A game code library needs a host. Breakpoints and watches last for this
editor session.

### Asset browser

Select a folder in the tree, use the breadcrumb buttons to go up, or use
Alt+Left and Alt+Right for navigation history. **View → New browser tab**
(Ctrl+T) opens a second location. Right-click a folder to pin it, give it a
color, open it in a tab or create an asset. Drag a Hierarchy entity onto a
folder to create a prefab.

- **Search** (Ctrl+F) checks paths and tags below the current folder. **Filter**
  restricts results by asset type. **View** controls sorting, grid/list mode
  and saved searches. Saved searches run from the project root. Use Ctrl+wheel
  or the size slider to resize the grid.
- **Import** copies selected files into the active folder. Desktop file drops
  prompt for confirmation. Folders and metadata are skipped. Include companion
  files for formats such as glTF, preserving relative paths. Name collisions
  receive a copy suffix. The browser does not rebuild external dependency trees.
- Use Ctrl+A, Ctrl+C and Ctrl+V for bulk work, Ctrl+D for copies beside the
  originals, F2 to rename, and Ctrl+Shift+N for a new folder. Drag selected
  files onto a folder to move them. Copies get independent UUIDs. Moving
  preserves UUIDs. Renaming and moving are blocked for open scenes and
  detected direct path references.
- **Tag selection** adds or removes selected items from a named collection.
  The sidebar shows collections, recent assets and issues. View preferences,
  favorites, colors, tags, recent items and searches live in
  `user_settings/assets.conf`.
- **Space** opens a quick preview. Models rotate and play their first embedded
  clip when available. Animation clips display moving keyframe timelines.
  Audio clips have a waveform and playback controls.
- **References and dependencies** lists indexed uses in both directions.
  The scan recognizes serialized UUIDs, project paths and glTF file URIs in
  supported text files. Code, binary references, unsaved scenes and dynamically
  built paths can be absent. Check these before confirming permanent deletion.

The browser refreshes its index periodically on a worker. Model and material
thumbnails prioritize visible results and reuse the previous image during
regeneration. Rendering runs on the editor GL thread in Edit mode, with
background texture preparation and PNG encoding. Right-click a model or
material and choose **Regenerate thumbnail** to force a refresh. Scene
thumbnails still come from the scene camera capture. Texture cards show the
imported image directly.

Selecting multiple textures opens their shared import settings in the Inspector.
Differing values show as Mixed. Editing a field changes that field on every
selected texture; choosing a preset changes all import settings. Apply saves and
reloads changed textures, and Revert discards unapplied edits. Selection alone
does not change files, and texture UUIDs and sprite regions are preserved.

### Animator

Select an `.animator` controller in Assets and open **Animator**. Use **+ State**
or drop a clip onto the canvas. Right-click a state and choose **Set As Entry**
to change the orange starting state. Green marks the active state on a bound
Animator.

Shift-drag from anywhere on a state to another state to create a transition.
You can also select the source, press **T**, then click the destination.
**Esc** cancels. Arrows point toward the destination. Opposite transitions
have separate lines. Hover a line for a summary or click it to edit blending,
exit time and conditions in the Inspector. **Delete** on the canvas removes
the selected transition or state.

Use **P** for parameters, **Ctrl+F** to find a state, **F** to frame it and
**Home** to fit the graph. **View** also offers a local Inspector, grid and
minimap. The Inspector's **Controller** tab gives access to layers and the
full controller settings.

#### Playback and motion previews

In Play mode, select an entity with an Animator. The bar above the graph
tracks the current state or transition. A green marker travels along the
active arrow during the configured transition interval. A zero-duration
transition switches immediately.

Select a state with an imported animation or a property clip. Expand
**Motion Preview** in the Inspector, press **Play**, or scrub the time bar.
The mesh uses the model's imported textures and materials in studio lighting.
Drag to orbit, adjust the zoom slider, or choose **Reset view**. Toggle
**Skeleton** to inspect joint motion. Animation-only files automatically
show the skeleton. Property clips show the selected track's first component.
Previewing samples a separate pose or curve. It does not change scene
properties or fire animation events.

#### Blend trees across models

1. Add a float such as `Speed` to **Parameters**. For Cartesian blending,
   add a second float such as `Turn`.
2. Set **3D Motion** to an animated model on a base state. This model supplies
   the mesh and skeleton. The selected **Animation** determines cycle length.
3. In **Blend Tree**, select **X parameter**. Leave **Y parameter** off for
   linear interpolation, or select another float to enable the 2D graph.
4. Use **+ Motion** to add rows. Each row defaults to **State model**.
   Drop another imported model onto **Source** to use its animations, select
   a clip, and enter its threshold or X and Y coordinates. **Clear** returns
   the row to the state model.
5. Drag on the graph to try parameter values. Colors match the motion rows.
   The displayed percentages are the normalized contribution of each motion.
   Preview playback samples each clip at the same fraction of its cycle.
   At runtime, set the same float parameters on the Animator.
6. For a single animation, choose **Single motion** under **X parameter**.
   The motion list is retained.

Invalid clips, incompatible sources and duplicate points after the first
are excluded. If all rows are invalid, the selected base animation plays.
The 2D graph uses Cartesian gradient bands, with the nearest motion as a
fallback outside the sample region.

#### Automatic animation retargeting

1. Put the character mesh on the entity's **Model** component, with
   **Model Animation** and **Animator** on the same entity. Choose a controller.
2. Set **3D Motion** on a state to an imported model containing animation.
   The source may be an animation-only export. A blend tree can also use
   a different **Source** for each row.
3. Select the bound entity and open **Motion Preview**. By default the preview
   uses the entity's model. To try another character, drag its model from
   Assets to **Preview target**. This override only affects the preview.
   **Clear** restores the automatic target.
4. Check the mapped joint count and scrub through the movement. Toggle
   **Skeleton** to inspect the arms, legs and root. The blend row's
   **Retargeted** tooltip shows the root motion multiplier.

Canis first checks exact joint names, then common humanoid names such as
`mixamorig:LeftArm` and `upperarm_l`. It checks parent relationships while
allowing intermediate helper bones. Motion is measured relative to the
source rest pose and applied to the target rest pose. Target segment lengths
and scale are preserved. Unmatched joints follow their parents in their
original local pose. Root travel scales with the median ratio of corresponding
bone lengths. Animation layer masks use the **target** bone names.

Ambiguous or unrelated hierarchies can fail to match. Check left/right labels,
parent chains and rest poses on both exports. A rejected blend motion is
skipped. An incompatible preview target displays the source with a warning.
#### Creatures and manual bone mapping

For rigs such as quadrupeds, Canis also compares the shape of each joint's
descendants and the directions of repeated branches. Joint order may differ.
Indistinguishable branches can remain unmapped. Use similar rest poses and
compatible parent chains. Canis cannot infer the purpose of an extra limb.

1. Select a state and open **Bone mapping** beside its external motion or
   different preview target. Check the source and target names at the top.
2. Filter target joints. In **Source**, choose a joint, **Automatic** to
   restore matching, or **Rest pose** to keep that joint's local rest transform.
3. Fix duplicate assignments or conflicting parent chains before playback.
   Close with **Done** and scrub the clip. **Reset mapping** clears overrides
   for this model pair. Overrides are stored in the Animator controller.

#### Plant feet during playback

Open **Foot contacts** on the state model or use the contact controls in
**Bone mapping**. Settings apply to all motions on that target in this
controller. Canis recognizes common foot, ankle, paw and hoof names. Check
**Foot** on the end of each two-bone leg if the names differ. Choose one
joint per leg. **Reset feet** restores automatic detection and defaults.

With **Plant feet** enabled, a foot near its rest height holds its world
position until it lifts or moves too far. Adjust **Floor offset** in model
units for clips with a different floor height. Reduce **Strength** to blend
the correction with the clip. Play continuously to see planting. Scrubbing
resets the anchors. The automatic solver assumes level ground and cannot
reach past the leg length. A successful terrain **FootPlacement** solve
takes priority.

#### Nested machines

Use **+ Machine** on the base graph. Double-click its card, add child states,
and choose **Set As Entry** on the starting child. Repeat for deeper nesting.
The path above the graph takes you to the parent or root. Use the **Machine**
field to move an existing state. State names stay unique throughout the controller.
A transition to a machine enters its starting child recursively. A child checks
its own transitions first, then its parent machines' exits, from nearest to
outermost. Keep a machine populated before using it as a destination.
Removing a machine promotes its children to its parent. Cross-level destinations
remain editable in the transition Inspector. The canvas draws edges between
states at the currently open level.

### ShaderGraph

Double-click a `.shadergraph` in **Assets** or choose **Create → Shader Graph**.
The editor remembers the last graph when you select another asset. Click the
graph name above the canvas to locate it in Assets.

- **Space** or **+ Node** opens a searchable palette. Type a node type,
  category or property name. Enter adds the first match. Dragging a wire into
  empty space opens the same palette and tries to connect a compatible pin.
- **Ctrl+F** locates an existing node by title, property name or ID. **F**
  frames the selection and **Home** fits the graph. Use the wheel to zoom,
  middle drag to pan and the minimap to navigate large graphs.
- Shift-click or drag a box to select nodes. Move the group together, use
  Ctrl+D to duplicate it or Ctrl+C and Ctrl+V to paste it within this graph.
  Internal wires follow the copies. Delete removes the selected nodes.
- **View** controls the Parameters panel, grid, snapping, minimap, wires and live
  previews. **Arrange by dependency** lays out nodes from inputs to outputs.
  Use graph undo to restore your previous layout.
- Use the left arrow in **Parameters** to collapse the panel and the toolbar
  button to restore it. **B** toggles it while the graph has focus. The canvas
  keeps its zoom and center point. A narrow dock hides the panel automatically.
- Click the chevron at the right of a node title to show or hide its square
  preview. Its ports stay fixed above the image. Opening a preview moves
  overlapping nodes below it down. Ctrl+Z undoes the expansion and spacing
  together. The graph remembers each choice. Existing
  graphs start with ordinary previews folded. New palette nodes open expanded.
  Use **View → Expand node previews** or **Collapse node previews** for the
  whole graph. Zoom in to see previews. A dedicated Preview node lets you
  choose a different output or mesh. Vertex-only operations need a vertex wire.
- Drag a parameter onto the canvas or click **+** to place a reference. Drop
  it on another row to reorder it and adopt the destination category. Type a
  category name in the expanded row to create a collapsible section. Search
  matches categories and names, even inside collapsed sections.
- **Node Settings** edits the selection. Float ranges add sliders. Enable
  **HDR** for colors above 1. Disable **Exposed** to always use the graph
  default. **Reset default** restores the type's initial value. **Reset** in
  the material inspector removes a material override.
- **Graph Settings** shows the final material. Drag the preview to orbit,
  scroll to zoom, and switch between sphere, plane and cube. Rebuild shows CPU
  source preparation time and source size.
- Turn on **Graph Settings → GPU timings** and expand the node previews to
  compare. The label above each measured node is the median of its last 15
  preview draws in microseconds. The material has its own reading. Green means
  under 50 µs, amber means 50 to under 200 µs and red means 200 µs or more.
  Measurements include the upstream calculations and mesh draw at 256 × 256.
  Do not add the labels together or use them as full-scene frame times.
  Collapsed nodes keep the last sample until a rebuild. Drivers without
  timestamp support display an unavailable message.
- Double-click a wire to insert a reroute. Shift-select nodes and enter a
  **Group** name and tint in Node Settings. To keep an independent local
  template, choose **View → Subgraph library → Save independent copy**.
  Templates live under `user_settings/subgraphs`. Reconnect external inputs
  after insertion.
- The canvas autosaves edits and regenerates shader assets after semantic
  changes. Ctrl+S requests a rebuild. A generation error appears in the graph.
  **View → Inspect generated GLSL** shows vertex and fragment source and
  offers a copy button for each stage.
- **Ctrl+Z** and **Ctrl+Y** operate on this graph while its canvas has focus.
  History is local to the current editor session. If another application
  changes the file during an edit, use **View → Save a recovery copy** before
  discarding local edits and reloading.

#### Linked subgraphs

1. Open any project shader graph and connect its **Color** output. You can also
   select nodes, make the desired result node active, and choose **View →
   Subgraph library → Create linked graph asset**. Enter a unique name first.
   This writes a new asset under `assets/Shaders/Subgraphs` using the active
   node's first output. The existing selection stays in place.
2. In the parent graph, open **+ Node** and search for the source by name.
   Select it under **Linked subgraphs**. Connect its **Value** output.
3. Use **Node Settings** to see which exposed parameters map to A through D.
   The first four exposed non-texture properties are available. Unwired inputs
   use the source defaults. Textures and other properties use source values.
   Only the expression feeding Color is shared. Alpha and vertex outputs
   remain local to the source graph.
4. Click **Open source**, edit the graph, then click **Back to parent**.
   Loaded parent graphs watch nested sources for changes. Renaming or
   reordering properties preserves wires by ID. Use **Refresh inputs** after
   changing the interface to adopt the new order. Wires to removed parameters
   are dropped.
5. Share the source asset and its metadata with the parent. Links use
   project-relative paths. After moving a source,
   choose its new path in **Node Settings → Source**.
   Missing sources and circular links report the affected node.

### Editor typography

The desktop editor uses Fira Sans at 16 px for controls and tabs, 15 px for
properties and trees, 14 px for secondary text and 20 px for titles. Adjust
the font and scale under **Project Settings → Editor**. Code keeps a separate
monospaced face and zoom setting. When relocating an editor build, copy
`editor_resources/` alongside the engine library to retain the bundled
typeface and its license.

**Windows** toggles individual panels. The editor remembers visibility and
docking separately. New layouts put Scene next to Game, Shader Graph, Animator
and Animation. Click the FPS indicator to toggle Profiler or hover it for
frame timings and entity count. In Console, **Filters** controls severity,
auto-scroll and duplicate grouping. A highlighted Filters button means at
least one severity is hidden.

The Scene toolbar shortens labels when the viewport is narrow. Hover a tool
to read its action. Highlighted controls show enabled snapping and grid modes.
Right-click Grid Snap to edit translation, rotation and scale increments.

Scene-view right-mouse flight (WASD/QE) slows continuously within eight metres
of the selected model's world bounds. Group selections use the closest child
model bounds; entities without models use their world position. Speed bottoms
out at 0.2 m/s so the camera can still leave a selection from inside it. With
no entity selected, normal 8 m/s flight is retained. Shift multiplies speed by
three, and diagonal input keeps the same total speed as a single axis. This
affects the editor's 3D camera only.

Scene tabs reuse the application's single live `Scene`. Before switching, the
editor captures the active scene YAML, terrain assets, hierarchy and selection
state, and history stacks in a `SceneTabState`. It restores the destination
snapshot into the same scene object and loads that asset's saved editor-camera
configuration. This avoids updating or rendering several worlds at once while
still preserving unsaved work in every open tab. A saved snapshot provides the
dirty-state baseline, and dirty tabs cannot be closed until saved.

Blockout Edit Mode is implemented in `src/EditorMeshEdit.cpp`. Tab on one
unlocked blockout converts its primitive into `EditableBlockoutMesh`, stored
inside `BlockoutShape` with indexed vertices and ordered face loops. Face slots
and vertex indices remain stable; removed face slots are empty. Edge adjacency
is derived from vertex pairs. `src/BlockoutEditing.cpp` implements quad-ring
splitting, region extrusion, coplanar dissolve, conversion, and topology
validation. Rendering triangulates the polygons; edited shapes use mesh
collision. Scene serialization, history snapshots, and OBJ baking all use the
same committed mesh. During a preview only render geometry changes; confirmation
updates collision and navigation and records a single history entry.

Editor framebuffer captures now include the composed UI when `--editor` is
combined with `--capture-dir` and `--stop-at`, allowing viewport UI checks as
well as runtime scene captures.

Inspector rendering is a mix of:

- script/component `DrawInspector` callbacks stored in `ScriptConf`
- generic registered-property drawing through `DrawInspectorField()`

## Conventions In This Codebase

These are the patterns the current engine code is leaning toward:

- prefer references over raw pointers when an object must exist
- use `HasComponent<T>()` or `HasComponents<T...>()` before fetching optional components
- use `GetComponent<T>()` as a reference-returning access point
- keep serialization and inspector behavior together in registration code
- prefer UUID-based asset references over path-based references
- keep gameplay-specific behavior inside `game/`, engine behavior inside `canis/`

## Suggested Starting Points

If you are trying to understand or extend the engine, these are good places to start:

- `canis/src/App.cpp`: engine boot, built-in component registration, serialization
- `canis/src/Scene.cpp`: scene lifecycle, system creation, entity load/save
- `canis/include/Canis/Entity.hpp`: entity, script, and component access model
- `canis/src/ECS/Systems/JoltPhysics3DSystem.cpp`: physics integration
- `game/src/RollABall/PlayerController.cpp`: example gameplay script
- `game/src/RollABall/PickupSpinner.cpp`: example sensor/trigger gameplay

## Future Documentation Ideas

This guide is intentionally broad. Good next docs to add later would be:

- a component reference
- a scene file format reference
- a physics guide with common gameplay patterns
- an asset pipeline guide
- an editor guide
- a scripting cookbook with examples

## Simulated headset input replay

With `--vr-sim`, `--input-script` JSON/YAML events can patch tracked poses and
controller input through a `vr` object. Times are simulation seconds. The same
payload works in immediate `--interactive-test` commands.

```json
{
  "events": [
    {"time": 0, "vr": {
      "head": {"position": [0, 1.66, 0], "rotation": [0, 0, 0]},
      "left": {"position": [-0.25, 1.2, -0.45]},
      "right": {"grip": {"position": [0.22, 1.50, 0.25]}, "squeeze": 0},
      "focus": true
    }},
    {"time": 0.2, "vr": {"right": {"squeeze": 1}}},
    {"time": 0.3, "vr": {"right": {"squeeze": 0, "position": [0.25, 1.35, -0.4]}}},
    {"time": 0.5, "vr": {"right": {"trigger": 1}}},
    {"time": 0.7, "vr": {"right": {"trigger": 0}}},
    {"time": 0.9, "vr": {"focus": false}},
    {"time": 1.0, "vr": {"focus": true}}
  ]
}
```

Positions are metres in tracking space, with +Y up and -Z forward. `rotation`
contains Euler XYZ degrees; `quaternion: [x,y,z,w]` takes precedence when both
are provided. Poses accept `valid: false` to simulate tracking loss, followed by
`valid: true` to recover. Each hand accepts `grip` and `aim` pose objects, or pose
fields directly as a grip shorthand. A changed grip also updates aim unless an
explicit aim is supplied in that patch.

Hand input fields are `active`, `trigger`, `squeeze`, `stick: [x,y]`, `select`,
`interact`, `jump`, `weaponSwitch`, and `grappleToggle`. Buttons are booleans;
trigger/squeeze are clamped to 0–1 and sticks to -1–1. `vr.focused` is an alias for
`vr.focus`. Unspecified fields persist, including while unfocused. All events due
on one frame are merged before tracked head, hands and stereo eyes are sampled.
There is no interpolation: throwing tests should supply successive physical hand
samples at the intended simulation rate. Malformed/non-finite patches are rejected
with a warning. Scripted tracking is ignored by real OpenXR sessions.

## Experimental Single-Pass Opaque VR

Set `CANIS_VR_SINGLE_PASS=1` before launching with `--vr` or `--vr-sim` to
experiment with submitting opaque world meshes once for both eyes. Leave it unset
(or set it to `0`) for the established two-pass renderer. This does not change the
requested OpenGL version: the desktop VR context requests 4.5, and the experiment
requires 4.1 viewport arrays and geometry-shader invocations. It does not require
`OVR_multiview`, which is absent on the tested RX 7700S Mesa desktop driver even
though that driver supports OpenGL 4.6.

The pass renders opaque geometry to two indexed viewports in a shared HDR atlas.
Cached shader variants run the existing vertex shader once per submitted vertex
and emit triangles for each eye from its world position. Existing object
instancing and model transforms are retained. Per-eye camera position is supplied
to fragment shaders for specular lighting. The shared directional shadow map is
still rendered once. Color and depth are then copied to each eye's intermediate
buffer before its skybox, transparent objects, trails, debug drawing, world UI and
post-processing. Bloom never crosses the stereo seam. OpenXR swapchain acquisition,
release, projection submission and comfort fade use the established per-eye path.

This is a geometry-shader-based opaque optimization, not hardware multiview or a
single pass for the entire frame. Shader variants support the engine's ordinary
`P`/`V` world-mesh contract with `vec3 worldPosition` or `fragmentWorldPos` outputs.
View-dependent vertex deformation, unknown interfaces and failed variants cause
fallback to the two-pass renderer for the remainder of the application session.
Shader recompilation invalidates cached variants. Unsupported GL versions,
unequal eye dimensions, active hardware foveation, or an oversized/incomplete
stereo framebuffer also retain/fall back to two-pass rendering. The pass submits
a conservative opaque superset instead of applying left-eye occlusion results to
both eyes. A scene with heavy hidden geometry or costly geometry shaders may lose
performance; measure representative scenes and actual headset resolution.

Validation in MatrixMechanic includes asymmetric projection / per-eye shading
pixel checks, existing instanced models with mirrored scales, renderer viewport
checks, and a 13-view stereo scene comparison. Run
`python3 scripts/halo/compare-stereo.py` from the game repository to reproduce the
on/off capture and timing comparison. GPU timer-query results and CPU submission
times exclude headset compositor cost; simulated VR does not establish headset
frame pacing or comfort. The feature remains opt-in pending physical headset
validation.


## Particle Emitters

Particle emitters expose **Spawn shape** with Box, Point and Plane (local XZ).
Box is the default to preserve existing effects. `spawnExtents` contains local half
extents; Plane uses its X/Z values and ignores Y. Point uses only the emitter origin.
Emitter rotation and parent scale affect the spawn region in both local and world
space. Native render tests verify all shapes under a rotated, scaled parent.

`useAgeUniforms` defaults to true for existing particle shaders. Disable it when a
shader does not consume particle age/lifetime uniforms; this leaves material field
overrides empty so opaque ShaderGraph particles can use dynamic instance batches.
Particle colour and scale still animate, and expiry still removes registry handles.

The first improvement pass follows five steps: profile ordinary weather, bound
particle growth/catch-up, make timing and randomness reproducible, add collision
effects, and expose controls with regressions. All five are implemented in the
native system. Simulation remains CPU-based and feeds the existing mesh renderer.

`maxParticles` defaults to 2048 and `maxSpawnPerFrame` to 512. Live limits include
impact particles, and reducing the live cap trims existing particles immediately.
Missed emissions above the frame budget are dropped rather than queued into future
frames. Continuous emitters age catch-up particles from their actual birth times
and stop spawning at their finite emission duration. Gravity and drag use analytic
integration; equivalent seeded runs at 30 and 120 updates/second match within the
native regression tolerance. Scratch buffers retain their capacity between frames.

`randomSeed=0` chooses a fresh seed when played. Positive seeds reproduce each
emitter independently of other effects. Inactive parents stop emission; deleting
an emitter or removing its component cleans its particles on the next update.
Changing a model/material path invalidates the emitter's asset cache.

**Collision** offers None, a cheap horizontal World plane at
`collisionPlaneHeight`, or swept native colliders through the scene physics API.
Connect `impactEmitter` to an authored emitter configured as a burst with
`playOnStart=false` and `destroyEntityWhenDone=false`. Impacts spawn at the hit
point, orient to its normal, and remain in world space. Multiple hits share the
target's live/frame budgets. A collision-disabled target avoids effect feedback.
The registry is mutated only after the particle update iteration completes.

The inspector has Restart, Stop and Clear controls and live/spawned/dropped/hit
counts. Stop drains an effect without destroying the authored emitter. In Edit
mode, stopped/cleared previews stay stopped until restarted or selected again.
Tests cover high-rate bursts, long frames, finite durations, invalid deltas, seeded
repeatability, parent activation, owner removal, and fast impacts on planes and
native walls. Mesh/sprite transparency batching, billboard rendering, richer
curves/shapes and GPU simulation remain separate scaling work for larger effects.

## Camera subjects and vegetation

A C# controller can call `camera.SetFocusSphere(worldCenter, radius)` when
following a subject and `camera.ClearFocusSphere()` when leaving follow mode.
The radius is in metres. This value belongs to the camera entity at runtime
and does not move the camera, change physics or enter the scene file.

Declare `uniform vec4 canisCameraFocus;` in a mesh shader to read the
selected camera's sphere. The centre is in xyz and the radius in w. A
zero radius disables the effect. Editor camera overrides, reflection
probes and VR views also receive zero. Test w before displacing vertices.

Desktop vertex shaders can opt into the first user clip distance with
`// CANIS_CLIP_DISTANCE_0`. Write `gl_ClipDistance[0]` on every path.
Positive values keep geometry, negative values cut it, and the rasterizer
interpolates the boundary across each triangle. Guard the assignment with
`#ifndef GL_ES` for WebGL. The clip applies to the bound program, so a
separate shadow shader can keep the original canopy silhouette.

## Soft Intersections for Transparent Meshes

A transparent material whose main shader declares an active `softSceneDepth`
sampler opts into an opaque-depth snapshot before transparent geometry. The
renderer supplies `softDepthAvailable`, `softDepthViewport` (x, y, width, height),
`softInverseProjection`, and `softTime` (simulation seconds, advanced once per
stereo frame). Texture unit 15 is reserved while drawing these materials; custom
material textures must not occupy that unit. Its prior texture and sampler are
restored afterward. The snapshot is a separate depth texture, never the depth
attachment currently being rendered into. Materials without this sampler incur
no depth copy. The current implementation detects the main material shader,
not independent material-slot shaders.

Use `(gl_FragCoord.xy - softDepthViewport.xy) / softDepthViewport.zw` to sample
the snapshot, reconstruct its view position with `softInverseProjection`, and
compare linear eye depths for an intersection fade. The viewport origin matters
for direct stereo mirrors. Single-pass opaque rendering is compatible: its
per-eye depth transfer happens before this transparent pass. A depth-bearing,
single-sampled draw target is required; for multisampled targets the availability
uniform is false and the shader must omit the depth fade. The built-in Cairo
light shafts demonstrate source UV fade, camera fade, inverted Fresnel, and
optional animated cloud modulation on top of this depth support.

## Sampling terrain under water

A shader on a `WaterSurface` can declare these uniforms to sample the closest
active terrain to the camera. Unit 13 is reserved for this opt-in sampler.
The renderer binds a single height field per draw. A shader spanning several
tiles should fall back outside the selected terrain.

```glsl
uniform bool waterTerrainAvailable;
uniform sampler2D waterTerrainHeights;
uniform mat4 waterTerrainFromWorld;
uniform vec2 waterTerrainTexelScale;
```

Transform the water point into terrain space. The texture holds signed local
heights in row order, with one half-float per sample and bilinear filtering.
For upright terrain, including yaw and scale, this gives vertical depth in
world units. A negative return value indicates no sample.

```glsl
float depthAt(vec3 world) {
    if (!waterTerrainAvailable || waterTerrainFromWorld[1].y <= .001)
        return -1.;
    vec3 local = (waterTerrainFromWorld * vec4(world, 1.)).xyz;
    vec2 uv = .5 + local.xz * waterTerrainTexelScale;
    vec2 edge = .5 / vec2(textureSize(waterTerrainHeights, 0));
    if (any(lessThan(uv, edge)) || any(greaterThan(uv, 1. - edge)))
        return -1.;
    float bed = textureLod(waterTerrainHeights, uv, 0.).r;
    return max(0., (local.y - bed) / waterTerrainFromWorld[1].y);
}
```

`TerrainAsset::SetHeight` marks the cached texture dirty. After directly
replacing or editing the public `heights` vector, call `MarkHeightmapDirty()`
once. The next draw uploads the new values.

## Static lighting and baked visibility (first performance pass)

This pass preserves imported vertex/lightmap irradiance, caches static directional
shadow depth, and adds offline visibility data. It does **not** generate new GI,
unwrap lightmap UVs, or replace dynamic point-light shading with a general lightmapper.
Research: [lightmap baking](https://docs.unity.com/en-us/engine/6000.6/manual/lighting-overview/direct-and-indirect-lighting/lightmapping/baking-before-runtime/lightmappers),
[baked visibility cells](https://docs.unity.com/en-us/engine/6000.5/manual/cameras/occlusion-culling/occlusion-culling),
and [visibility for lighting](https://developer.nvidia.com/gpugems/gpugems/part-ii-lighting-and-shadows/chapter-15-managing-visibility-pixel-lighting).

Implementation sequence: establish a source-mesh baseline; reuse static shadow
work; partition immutable meshes and bake conservative visibility; compare both
VR eyes and independent feature switches; validate the mission and loading cost.
A general authoring lightmapper remains a separate project.

### Static shadow depth

`Model.static` casters without deformation or animation populate a cached depth
map. Moving casters render into a fresh copy of that map each frame, so moving
objects continue casting and receiving shadows. The cache key includes static
membership, hierarchy transforms, model geometry revision, node selection, light
matrix and shadow shader program. Moving/removing a static object or changing the
light direction rebuilds the map. Coverage fits a bounded slice of the visible
frustum, including room for snapping, so orbit cameras keep the viewed scene
inside the shadow map. A rotation-independent sphere preserves stable sizing.
The far map advances in approximately 8 m blocks aligned to complete shadow
texels. The near map uses approximately 2 m blocks to keep its tighter fit. Each
map caches static depth independently and rebuilds it after a volume transition.

Compatible desktop renderers use a second depth map at the configured shadow
resolution to give nearby shadows more detail. The last quarter of the near
range blends into the far map. Shadows fade over the last 15% of their range.
WebGL, VR, and reflection captures use a single map. Materials using
`[CANIS SHADOW SAMPLING]` and generated
Shader Graph materials receive the shared shadow filter. The default filter
weights each depth comparison by the receiver's sub-texel position for smooth
shadow edges, and uses the receiver plane slope when comparing depth.

People close to the camera get a third shadow map of their own. It follows the
characters with living skin that stand within 5.5 m and covers only the part of them
in the picture, so a chin throws a clean shadow on a neck. Its weight falls from
full at 4 m to nothing at 5.5 m (`ShadowCloseUp` in `DirectionalShadowFit.hpp`).
`GraphicsSettings::shadowCascades` is 3 for this, 2 turns it off. Without such a character nearby it is neither drawn nor read.
OpenGL uses texture unit 16 for it, where the driver offers that many; macOS and
the web keep the two maps.

To prepare a costly model during map loading, call
`MeshRenderer3DSystem::QueueMaterialWarmup(modelPath, materialPath, pass)` once
after the scene is ready. This loads the two assets and queues a single
scissored triangle on the next normal camera pass. Duplicate pending requests
are coalesced. The draw uses the map's actual framebuffer, shadows and probes
because a driver can specialize a linked program again when these change.
Select `MaterialPass::Opaque` or `MaterialPass::Transparent` to match the depth write state. Queue both for a fading object.
Look for **Material warmup** under **Transparent geometry**.
This adds time to the first draw. Use it selectively for static meshes with
a measured first-use stall. Reflection capture and stereo passes skip the queue.

Set `GraphicsSettings::shadowDistance` to override the automatic shadow range.
Set `CANIS_SHADOW_CASCADES=1` to compare with the single-map path. Set
`CANIS_SHADOW_SOFTNESS=0.025` to enable optional contact-hardening soft shadows.
This value is the light's angular radius in radians. The filter uses a five-tap
blocker search and caps its filter radius at four texels. The default is zero.

Set `CANIS_DISABLE_STATIC_SHADOW_CACHE=1` to compare full shadow rendering with
identical light-space projection. Dynamic models must not be opted into visibility
bakes; movement of an ordinary `static` model still invalidates its shadow cache.

Directional shadow depth uses texture unit 6. The desktop near map uses unit 12
when the renderer stores reflection probes in a cube array. Shader
linking caches active uniform types; the renderer uses nearest raw-depth sampling
for `sampler2D` and linear comparison sampling for `sampler2DShadow`. The shadow
unit's prior sampler binding is restored after rendering. These modes must agree
with the GLSL sampler type ([OpenGL sampling rules](https://wikis.khronos.org/opengl/Sampler_Object)).
The GPU regression imports normal-mapped geometry and alternates both shader
types, checking that normal maps cannot replace shadow depth.
Material samplers cover units 0–5, including normal maps. Linear magnification,
trilinear mipmaps and anisotropic filtering keep close wet highlights smooth while
leaving shared texture defaults and UI rendering unchanged. Probe fingerprints
include a capture revision so older nearest-normal captures are rebuilt once.

Instanced draws now restore attribute 7 to the imported vertex-color stream.
Without this restoration, an instanced shadow pass replaced baked irradiance with
instance colors in the subsequent ordinary draw. Adjacent primitives also reuse
unchanged material bindings and model uniforms within one draw invocation.

### Offline visibility

`canis-asset-tool bake-visibility INPUT.gltf OUTPUT.gltf [chunkSize cellSize minX minY minZ dimX dimY dimZ]`
partitions rigid meshes and writes `OUTPUT.gltf.visibility` entirely in C++.
Animated/skinned inputs are rejected. Transparent primitives are retained and never
used as occluders. Source assets remain unchanged; external image references are rebased.

The bake considers only opaque triangles in the same immutable asset. A target
chunk is hidden only if its complete bounding box lies behind a triangle from
**every** corner of the camera cell. It intersects the corresponding convex shadow
volumes; it does not guess visibility from a handful of sampled rays. Door holes
and uncertain cases stay visible. Moving doors and other changing occluders must
remain separate from the immutable input. Transparent/cutout/displaced geometry
must not be supplied as occluders. Largest-face selection intentionally sacrifices
some culling opportunities to bound bake time. The native CLI accepts chunk size, cell size, minimum and dimensions as positional arguments; the C++ API also exposes the occluder budget.

Opt in on the rendered component:

```yaml
Canis::Model:
  ModelAsset: {path: assets/Models/compiled-station.gltf}
  static: true
  bakedVisibility: true
```

`bakedVisibility` is saved and exposed in the Model inspector. It is an explicit
contract that the render shader leaves the mesh rigid and opaque. Animated and
transparent entities bypass the bake. For custom shaders, clear the flag before
introducing vertex displacement or alpha clipping. Baked mesh bounds provide
primitive-level frustum rejection even outside the baked camera volume; PVS
occlusion outside that volume falls back to visible. A CRC of the complete glTF
and referenced buffer bytes invalidates stale tables when the output geometry or
node hierarchy changes. Native builds use zlib CRC-32 when available (SDL fallback
otherwise), avoiding several seconds of scalar checksum work on large levels.
Malformed/stale tables render all geometry; replacing
runtime geometry clears the bake. Changing an input source requires rebaking its
derived output; the Cairo scene builder checks the recorded source CRC for this.

Single-pass stereo queries both eye frusta and cells and retains the union of
visible chunks. Shadow passes never use camera occlusion data. Runtime transforms
are converted into model-local coordinates, allowing a whole rigid assembly to
move without making its own visibility proof stale.

`CANIS_DISABLE_BAKED_VISIBILITY=1` disables primitive bounds and PVS together.
`CANIS_DISABLE_BAKED_OCCLUSION=1` disables only PVS while retaining frustum rejection.
The frame metrics include rejected primitives in `culled` and avoided static
shadow work is visible in `shadow_draws`.

Validation: `CanisRenderOptimizationTests` covers both-eye visibility, outside-cell
fallback, invalid matrices, stale CRCs, static shadow reuse and invalidation,
dynamic shadow composition, geometry edits, and preservation of vertex colors
across instanced passes. `CanisNativeBakeTests` checks the offline proof, partial coverage, camera cells crossing occluders, and native lighting/import behavior.

### Environment panel controls

The Environment panel now groups Lightmap Baking and Baked Occlusion controls.
Its settings serialize under `Environment.Baking` and participate in normal scene
save/history. Lightmaps defaults on and sets the `disableBakedLighting` uniform;
imported-lighting shaders must honor that uniform (the Cairo shader does). New
Native C++ baking generates shadowed direct irradiance, ambient occlusion and one diffuse
bounce in subdivided vertex colors. This is vertex lighting, not a UV lightmap atlas.
Static Shadows enables cached directional depth; Rebuild Static Shadows invalidates it.
Occlusion switches PVS independently of primitive frustum culling.

The native bake runs asynchronously on a detached scene snapshot. Runs start in Edit
mode; completed jobs wait for Edit mode before applying. There is no external baker
Program/Arguments setting or Python process. Save the scene after applying the bake.
`canis-asset-tool bake-lighting INPUT.scene OUTPUT_MODEL_DIRECTORY [vertexSpacing indirectSamples]`
also creates an adjacent `INPUT-baked.scene` using the same implementation.
Imported material slots remain editable and collision keeps the original unsubdivided mesh.

### Local reflection probes and indirect illumination

In **Environment → Reflection probes / Global illumination**, add up to six probes.
Place each capture point in open space inside its room, set its world-aligned box
half extents to that room, and use the blend distance to fade outside the projection box
boundary. Surface reflections remain visible on the box boundaries, and reflected
rays leaving a neighboring room are rejected. Overlapping probes blend per fragment; outside all boxes they contribute
nothing. Settings are saved under `Environment.LightingProbes` and are also available
through `Scene::GetLightingProbes()`.

The renderer captures six 64×64 HDR faces from static models and the sky on first
render, then reuses those textures for both VR eyes. Changing probe settings causes
a recapture; after editing geometry, materials or lights, click **Recapture lighting
probes** (or call `InvalidateLightingProbes`). Captures can be persisted through each probe's `CachePath`; valid caches reload without recapturing. Fresh captures require six
scene views per probe (36 at the six-probe limit). These are cubemaps, not lightmap
atlases.

Diffuse indirect lighting is a solid-angle-weighted projection of captured radiance
onto nine spherical-harmonic coefficients, convolved with the cosine kernel. This
provides approximate one-bounce color bleeding from directly lit or emissive static
surfaces. Existing lightmapped geometry can contribute its baked radiance. It does
not solve additional dynamic bounces or bake new lightmaps. Local box projection
corrects reflection parallax; ordinary mipmaps provide approximate roughness blur,
not a GGX prefilter or a split-sum BRDF integration. Boxes have no visibility field,
so keep them inside rooms to limit light leakage through walls.

Shader integration is explicit: add `[CANIS PROBE LIGHTING]` after the version
marker, then add `CanisProbeLighting(worldPosition, normal, viewDirection,
linearAlbedo, roughness, fresnelF0, diffuseWeight)` before display conversion. During
`canisProbeCapture`, output linear radiance without tone mapping or gamma encoding.
Set diffuseWeight to zero on surfaces already receiving baked diffuse GI to avoid
counting it twice. The default model, Cairo gameplay, worn hangar, and Anniversary
shaders implement this contract. Other custom shaders and shader graphs must opt in;
their existing output is otherwise captured as-is. Texture units 8–11 are reserved
for probe maps in participating shaders. Material previews start with probes off.

Research: [Ramamoorthi and Hanrahan's irradiance representation](https://lightfield.stanford.edu/papers/envmap/)
establishes the compact nine-coefficient diffuse approximation;
[Unity's box projection documentation](https://docs.unity.com/en-us/engine/6000.5/manual/lighting-overview/reflections/advanced-ref-probe)
describes the local reflection correction used here. The implementation deliberately
uses bounded static captures to suit the existing forward OpenGL and VR renderer.

### Room partitions for static visibility

The native converter uses a conservative spatial grid. Room grouping is not inferred
from mesh names; uncertain visibility stays visible.

### Desktop focus, controller availability and frame pacing

Managed gameplay can read `Input.Focused` and `Input.GamepadConnected` alongside
immutable action snapshots. Focus reflects the game window/editor routing state;
controller availability includes the runtime's synthetic gamepad feed. Respond to
`ActionSnapshot.Canceled` with `FocusLost`, `Disconnected` or `BackendChanged` by
suspending held actions. Availability alone is insufficient when another controller
remains connected. A fresh release/press gate prevents firing or jumping through
pause, focus recovery or an input backend change.

`Application.FrameLimit` reads/writes the runtime rendering target. Zero removes
pacing; it does not alter the simulation delta. Values must be finite and in
0–100000. Scene-specific presentation should save the prior limit and restore it
on teardown; XR pacing remains controlled by the XR session.

Runtime input timelines now accept top-level `focus: false/true` and
`gamepad: {connected: false/true}` for reproducible input-loss/recovery checks.
These exercise game input cancellation and synthetic availability, rather than
changing desktop OS focus or unplugging physical hardware. Disconnect clears the
synthetic source; a reconnect starts neutral. Existing key/button/axis events
continue to work. Physical SDL hotplug, focus and controller-origin glyph validation
remain separate acceptance checks.

Desktop input focus tracks actual focus loss, hiding and minimizing. An SDL
`WINDOW_OCCLUDED` notification does not imply focus loss and no longer cancels game
input: compositors can deliver it after a focused window is restored. Native mouse
positions outside an editor Game viewport are converted from SDL window coordinates
to drawable pixels before UI projection, matching fractional/high-DPI menu layouts.
`CanisInputFocusTests` checks Enter/click after focused occlusion, focus/minimize
recovery and 2×/1.25× coordinate scaling through the same input implementation.

### UI spatial data and layout

UI entities use one `Transform` for position (including Z depth), quaternion rotation, scale, parent, and children. `RectLayout` contains size, anchors, pivot and visual offsets; adding it ensures a Transform exists. Its convenience methods forward spatial changes to that Transform. `RectLayout.opacity` multiplies sprite and text alpha through the shared hierarchy, including Transform-only grouping entities. Anchoring is part of the Transform matrix, so world-position queries and UI rendering agree. World-space Canvas roots use Transform for the physical plane; layout inside the canvas starts at its local origin.

Legacy `Canis::RectTransform` scene/prefab nodes upgrade during loading. Saving emits only `Canis::Transform` and `Canis::RectLayout`. To migrate files without changing unrelated components, run `python3 canis/tools/migrate-rect-layout.py --write project/assets`. Old 2D position/rotation/scale/depth move to Transform, and hierarchy links merge into its single parent/children graph.

### Native component Create

`Entity::AddComponent<T>()` binds the canonical entity, ensures required dependencies, and calls an available public `Create()` once for a new component. Re-adding an existing component returns it without calling Create again; `AddOrReplaceComponent<T>()` initializes the replacement. Components without Create keep their normal data-only behavior.

Scene/prefab decoding defers native Create until all saved fields, entity references and hierarchy links are ready, before script Create/Ready. Editor attachment and registered native components use the same path; registration macros must not invoke Create separately. `ComponentCreateScope` can defer initialization while constructing a group of components or assigning their initial fields. Removing/replacing a pending component cancels its old initializer. A failed initialization scope or scene unload clears pending callbacks.
