# Canis MCP

Run disposable playtests or inspect a desktop editor from a local MCP client.
Use trusted projects only. Tests copy the runtime to protect authored files.
Game scripts and native code still run with your user permissions.

## Set up a project

Use the standalone `canis-mcp` executable from a matching Canis release when
available. Extract the entire archive and keep the executable beside its
bundled dependencies. Windows uses `canis-mcp.exe`.

Alternatively, use Python 3.11 or newer and uv. From a game repository with
Canis checked out under `canis/`, build the game and run the following commands.

```sh
uv run --locked --project canis/tools/canis-mcp canis-mcp init
uv run --locked --project canis/tools/canis-mcp canis-mcp --profile canis-mcp.json --check
```

With a standalone executable on your PATH, use the shorter commands.

```sh
canis-mcp init
canis-mcp --profile canis-mcp.json --check
```

By default, the runtime lives under `project/`. It contains the game binary,
`project_settings/project.canis` and `assets/`. For another layout, use
`canis-mcp init --runtime "My Game" --output studio.json`. Use
`--executable studio` to override the executable name.

The generated profile is a snapshot. Review its scene list before connecting.
For example, `assets/scenes/default.scene` becomes `scenes/default`. Remove
prefabs and any scenes you want to exclude. Paths are relative to the profile.
Store test artifacts outside the runtime. To refresh the list, generate a new
file with `--output` and merge the changes. Init never overwrites a profile.

## Connect a client

Use absolute paths in your client's stdio configuration. For a source install,
the executable is in `canis/tools/canis-mcp/.venv/bin/` on Linux and macOS or
`canis/tools/canis-mcp/.venv/Scripts/` on Windows.

```json
{
  "mcpServers": {
    "canis": {
      "command": "/absolute/path/to/canis-mcp",
      "args": ["--profile", "/absolute/path/to/canis-mcp.json"]
    }
  }
}
```

1. Call `canis_start_test` with a scene alias. Keep the returned session ID.
2. Use `canis_step` to advance frames and `canis_get_capture` to inspect images.
3. Call `canis_end_test` to stop the game and verify its final manifest.

## Inspect a live editor

Configure a desktop editor build with `-DCANIS_ENABLE_MCP=ON`. The bridge
defaults to off. Building the game or the bridge needs no MCP Python packages.
Launch the game from its runtime directory with `--editor`. Choose
**Windows → Enable local MCP** and grant only the access needed. Inspection
starts read-only. Control, editing and saving require additional permissions.
Use **Disconnect MCP** to end the session. Keep `user_settings/mcp/` private.

Call `canis_list_editors`, then `canis_attach` with the selected instance.
Use `canis_list_components` to discover registered native types and field names.
Pass the returned `next` as `offset` until it is null. For C# scripts use
`canis_get_managed_types` with a scene token and entity UUID. Native registered field readers start empty. To
allow specific values, edit the profile and restart the server. For example,
use `"readers": {"Game::Health": ["currentHealth", "maxHealth"]}` for a
project that registers those fields.

Use `canis_get_scene` for the current scene token and revision before inspecting
entities or previewing edits. Recheck after switching tabs or entering Play.
If a save was interrupted, close the editor and review
`canis-mcp --profile canis-mcp.json --recover check` before running
`--recover restore` with the same profile.

## Test and package

From the source directory containing this README, run the commands below.
Set `CANIS_TRANSPORT_TEST` to the absolute path of the CanisMcpTransportFixture
binary to include native transport tests. Build that target with
`BUILD_TESTING` and `CANIS_ENABLE_MCP` enabled.

```sh
uv run --locked python -m pytest -q
uv run --locked python package.py
```

Distribute the entire `dist/canis-mcp/` folder for the target OS and CPU.
Keep project profiles, sample scenes and game-specific tests in the game repository.
