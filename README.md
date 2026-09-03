# Levi ECS

Levi ECS is an experimental 2D game engine and editor built around a C++20 core,
[Flecs](https://www.flecs.dev/) entities, and hot-reloadable Lua gameplay code.
The editor provides a scene hierarchy, component inspector, project explorer,
system panel, and an embedded game viewport.

![Lua hot reload demo](demo/levi-demo-gif.gif)

> Levi ECS is currently version `0.1.0` and is under active development. APIs and
> scene formats may change.

## Features

- C++20 engine core with SDL3 rendering
- Flecs v4 entity-component-system architecture
- Lua scripting through sol2, including hot reload
- Dear ImGui docking editor
- JSON scene authoring and binary scene export
- Play, pause, resume, and stop controls with edit-scene restoration
- Box2D rigid bodies, colliders, forces, impulses, sensors, and contact queries
- Keyboard and mouse input exposed to Lua
- 2D cameras with movement, zoom, and screen shake
- Asset browsing, image thumbnails, and drag-and-drop asset paths
- Generated Lua Language Server metadata for engine APIs
- CMake builds and CTest coverage on Windows, Linux, and macOS

## Quick start

### Requirements

- A C++20 compiler:
  - Windows: Visual Studio 2022 with the **Desktop development with C++** workload
  - Linux: GCC 11+ or Clang 13+
  - macOS: a recent Apple Clang toolchain
- CMake 3.24 or newer
- Ninja is optional, but recommended

The source dependencies are vendored in `third_party/`. Linux still requires the
native window-system development packages listed below.

### Build

On Windows, from a PowerShell prompt in the repository root:

```powershell
.\scripts\build.ps1
```

On Linux or macOS:

```bash
chmod +x scripts/build.sh
./scripts/build.sh --deps # optional: install platform dependencies
./scripts/build.sh
```

The build scripts prefer Ninja when it is installed and place the editor in
`bin/`.

### Run the editor

Run the editor from the repository root so it can locate the bundled demo
project:

```powershell
# Windows
.\bin\LeviEditor.exe
```

```bash
# Linux or macOS
./bin/LeviEditor
```

The editor initially opens `projects/demo-project`. Use **Project > Open
Project...** (`Ctrl+O`) to select another project directory.

## Build without the helper scripts

For a single-config generator such as Ninja or Unix Makefiles:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
```

For Visual Studio or another multi-config generator:

```powershell
cmake -S . -B build
cmake --build build --config Debug
```

On Ubuntu or Debian, install SDL's native platform dependencies before
configuring:

```bash
sudo apt-get update
sudo apt-get install -y build-essential git cmake \
  libx11-dev libxext-dev libxrandr-dev libxinerama-dev \
  libxcursor-dev libxi-dev libwayland-dev libxkbcommon-dev
```

## Editor workflow

The editor separates scene authoring from runtime simulation:

1. Add entities and edit their components in **Edit** mode.
2. Press **Play** to run Lua `onInit` callbacks and start simulation.
3. Use **Pause** and **Resume** to inspect runtime state.
4. Press **Stop** to call script shutdown hooks, remove runtime script-owned
   entities, and restore the scene snapshot captured when Play began.

Scene editing and scene loading are disabled while the game is running.

### Useful shortcuts

| Shortcut | Action |
| --- | --- |
| `Ctrl+O` | Open a project |
| `Ctrl+S` | Save the active scene |
| `Ctrl+Shift+S` | Save the scene under a new name |
| `Ctrl+L` | Load a JSON or binary scene |
| `Ctrl+Z` | Undo the latest editor command |
| `Ctrl+Y` | Redo the latest editor command |
| `Delete` | Delete the selected hierarchy entity |

Scene files can also be opened from the Project Explorer. Image assets can be
dragged into compatible Sprite or Lua `AssetPath` fields in the Inspector.

## Project layout

A Levi project uses this basic structure:

```text
my-project/
├── assets/          # Images and other game assets
├── editor-configs/  # Per-project editor layout
├── scenes/          # .levscene.json and .levscene.bin files
└── scripts/         # Lua components, systems, and lifecycle scripts
```

Loading a project executes its Lua files in Edit mode so component schemas and
systems are available to the editor. Gameplay initialization is deferred until
Play.

## Lua scripting

Scripts can define any of these lifecycle callbacks:

- `onInit()` when Play starts or a script is reloaded
- `onUpdate(deltaTime)` once per running frame
- `onStop()` and `onShutdown()` when Play stops or a script is replaced
- `onSceneUnload(previousPath)` before a runtime scene change
- `onSceneLoaded(newPath)` after a successful runtime scene change
- `onSceneLoadFailed(path, message)` after a failed runtime scene change

The following example creates a sprite and moves it in a circle:

```lua
local player
local elapsed = 0

function onInit()
    player = ECS.createEntity("Player")
    if not player then
        player = ECS.findEntity("Player")
    end

    ECS.addPosition(player, 400, 300)
    ECS.addSprite(player, "assets/player.jpg", 100, 100)
end

function onUpdate(deltaTime)
    elapsed = elapsed + deltaTime
    local radius = 100
    local speed = 3
    ECS.setPosition(
        player,
        400 + math.cos(elapsed * speed) * radius,
        300 + math.sin(elapsed * speed) * radius
    )
end
```

`ECS.createEntity(name)` returns `nil` when the root name is already in use.
Entities created by a script are owned by that script and are cleaned up on
reload or Stop. `ECS.findEntity(name)` finds an existing entity without taking
ownership, while `ECS.deleteEntity(id)` succeeds only for an entity owned by the
calling script.

See [`projects/demo-project/scripts`](projects/demo-project/scripts) for complete
examples.

### Input and physics

Lua can read input and control Box2D bodies:

```lua
function onUpdate(deltaTime)
    if Input.isKeyDown("W") then
        local position = ECS.getPosition(player)
        ECS.setPosition(player, position.x, position.y - 200 * deltaTime)
    end

    if Input.isKeyPressed("SPACE") then
        Physics.applyImpulse(player, 0, -1.8)
    end

    if Physics.beganContact(player, ground) then
        Camera.shake(0.35, 0.15)
    end
end

ECS.addAABBCollider(player, 64, 64)
ECS.addRigidBody(player, RigidBodyType2D.Dynamic)

ECS.addAABBCollider(ground, 800, 40)
ECS.addRigidBody(ground, RigidBodyType2D.Static)
```

Positions and velocities use pixels. Forces and impulses use Box2D's Newton
units. Physics runs at a fixed 60 Hz with four solver substeps.

Input includes key down/pressed/released queries, mouse button queries, and
mouse position. Physics includes begin/end/current contact queries and
`overlaps`, `overlapsAABB`, and `overlapsCircle` helpers.

### Camera

An active `Camera2D` treats its position as the world point at the center of the
viewport. Without an active camera, rendering uses screen-space coordinates.

```lua
local camera = ECS.createEntity("MainCamera")
if not camera then camera = ECS.findEntity("MainCamera") end

ECS.addPosition(camera, 0, 0)
ECS.addCamera(camera, 1.0)
Camera.setActive(camera)

function onUpdate(deltaTime)
    local distance = 300 * deltaTime
    if Input.isKeyDown("A") then Camera.move(-distance, 0) end
    if Input.isKeyDown("D") then Camera.move(distance, 0) end
end
```

## Scenes

The editor saves authoring data as human-readable `*.levscene.json` files and
can export `scenes/main.levscene.bin`. Runtime-only handles are not serialized;
physics state is rebuilt safely when Play starts and when scenes change.

Runtime scene requests are queued until the current Lua/Flecs update completes:

```lua
if levelComplete then
    Scene.load("scenes/level_2.levscene.json")
end

-- Other helpers:
local currentPath = Scene.current()
Scene.reload()
```

Runtime paths must remain inside the active project. Stopping Play restores both
the scene and active scene path captured at the beginning of the run.

## Lua editor support

When a project is loaded, Levi regenerates Lua Language Server metadata in the
project root and its `scripts/` directory. Open either directory in an editor
with [LuaLS](https://luals.github.io/) to get completions and diagnostics for
`ECS`, `Input`, `Physics`, `Camera`, `Scene`, and Levi component types.

Generated definitions under `scripts/levi-api/` are editor metadata only; the
engine does not execute them. Levi opens Lua files in the system's configured
external editor and does not currently embed a text editor or LSP client.

## Tests and formatting

Build and run the test suite with CTest:

```bash
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

If `clang-format` is installed, format project-owned C and C++ files with:

```bash
cmake --build build --target clang-format
```

Vendored dependencies are intentionally excluded from the formatting target.

## Architecture

Levi currently ships as one editor executable linked against the static engine
library. `EngineCore` owns the SDL window, renderer, viewport texture, ImGui
backends, Flecs world, project assets, and Lua runtime; the editor supplies the
docked UI callback that operates on those services.

```mermaid
flowchart TB
    subgraph Project["Game project"]
        Assets["assets/<br/>textures and resources"]
        Scripts["scripts/<br/>Lua components and systems"]
        Scenes["scenes/<br/>JSON and binary scenes"]
        EditorConfig["editor-configs/<br/>ImGui layout"]
    end

    subgraph Editor["LeviEditor executable"]
        EditorHost["Editor host<br/>main.cpp"]
        Panels["ImGui panels<br/>Hierarchy · Inspector · Systems<br/>Project Explorer · Viewport"]
        History["UndoRedoManager<br/>Editor commands"]
    end

    subgraph Core["LeviEngine static library"]
        EngineCore["EngineCore<br/>lifecycle and frame orchestration"]
        Input["Input<br/>keyboard and mouse state"]
        LuaManager["LuaScriptManager<br/>sol2 environments · hot reload<br/>script ownership · Lua API"]
        SceneSerializer["SceneSerializer<br/>JSON and binary persistence"]
        AssetManager["AssetManager<br/>project paths and texture cache"]
        World["Flecs world<br/>entities and components"]
        Modules["ECS modules and systems<br/>Transform · Physics · Render"]
        Physics["Physics2D<br/>fixed-step bodies and contacts"]
        Render["SDL3 renderer<br/>1920×1080 viewport target"]
    end

    subgraph Dependencies["Vendored runtime dependencies"]
        SDL3["SDL3 and SDL_image"]
        Flecs["Flecs v4"]
        Lua["Lua and sol2"]
        Box2D["Box2D 3.1.1"]
        ImGui["Dear ImGui docking"]
    end

    EditorHost -->|"creates and runs"| EngineCore
    EditorHost --> Panels
    Panels -->|"inspect and mutate"| World
    Panels --> History
    History -->|"undo and redo ECS edits"| World

    EditorConfig --> Panels
    Assets --> AssetManager
    Scripts --> LuaManager
    Scenes <--> SceneSerializer

    EngineCore --> Input
    EngineCore --> LuaManager
    EngineCore --> SceneSerializer
    EngineCore --> AssetManager
    EngineCore --> World
    EngineCore --> Render

    LuaManager -->|"ECS, Input, Physics,<br/>Camera and Scene bindings"| World
    World --> Modules
    Modules --> Physics
    Modules --> Render
    Physics -->|"sync transforms and contacts"| World
    AssetManager -->|"textures"| Render
    Render -->|"viewport texture"| Panels

    Input --> SDL3
    Render --> SDL3
    AssetManager --> SDL3
    World --> Flecs
    LuaManager --> Lua
    Physics --> Box2D
    Panels --> ImGui
```

### Runtime frame flow

```mermaid
flowchart LR
    Events["Poll SDL events<br/>update Input"] --> Reload["Check Lua files<br/>and hot reload"]
    Reload --> State{"Play state?"}
    State -->|"Playing"| LuaUpdate["Lua onUpdate"]
    State -->|"Edit or Paused"| NoSimulation["Simulation time scale = 0"]
    LuaUpdate --> SceneRequest{"Pending scene<br/>request?"}
    SceneRequest -->|"Yes"| SceneLoad["Load at safe<br/>frame boundary"]
    SceneRequest -->|"No"| LuaSystems["Execute registered<br/>Lua systems"]
    LuaSystems --> Progress["Flecs world.progress<br/>transform · physics · render"]
    SceneLoad --> Progress
    NoSimulation --> Progress
    Progress --> GameRender["Viewport texture ready"]
    GameRender --> EditorRender["Build and render<br/>ImGui editor"]
    EditorRender --> Present["Present SDL frame"]
```

Play captures the editable world through `SceneSerializer` before starting the
Lua runtime. Stop shuts scripts down, restores that snapshot, resets physics,
and returns to Edit mode. Runtime scene changes are queued until Lua/Flecs
deferred work has completed, avoiding world mutation during active queries.

The current boundary is intentionally documented as implemented: ImGui is still
initialized and rendered by `EngineCore`. Splitting the editor host from a
lightweight standalone runtime remains a roadmap item.

The repository is split into these main directories:

| Path | Purpose |
| --- | --- |
| `engine/` | Static engine library: rendering, ECS integration, scripting, input, physics, cameras, and scenes |
| `editor/` | `LeviEditor` application and editor panels |
| `projects/` | Game projects, including the bundled demo |
| `tests/` | Engine and editor unit/integration tests |
| `scripts/` | Cross-platform build helpers |
| `third_party/` | Vendored dependencies |
| `demo/` | README media |

## License

Levi ECS is available under the [MIT License](LICENSE).
