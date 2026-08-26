# 📄 Levi-ECS Engine

**Levi** is a high-performance 2D Game Engine focused on **Entity Component System (ECS)** architecture and **C++ Hot-reloading**. Built for modern game development workflows with a minimal feedback loop.

1. [Video Demo](#video-demo)
2. [Key Features](#-key-features)
3. [Architecture](#-architecture)
4. [Scripting Examples](#-scripting-examples)
5. [Build Instructions](#%EF%B8%8F-build-instructions)
6. [Project Structure](#-project-structure)
7. [License](#-license)

**Hot Reloading with Lua**

![Hot Reloading with Lua Demo](demo/levi-demo-gif.gif)

---
## Video Demo

https://github.com/user-attachments/assets/11788033-533e-47e3-a2be-a44198be4eff

---

## 🚀 Key Features
*   **Engine Core:** Powered by **C++20** and **SDL3**.
*   **Architecture:** Data-oriented design using **Flecs (v4)** ECS.
*   **Hot-reloading:** Change game logic on the fly using **Lua scripting** (via **sol2**).
*   **Asset Management:** Centralized management for textures and resources.
*   **2D Rendering:** Hardware-accelerated sprites, animations, and lighting.
*   **Studio Editor:** Integrated GUI built with **Dear ImGui (Docking)**.
*   **Cross-platform:** Support for **Windows**, **Linux**, and **macOS** via CMake.

---

## 🏗 Architecture

The engine is designed with a clear separation between the C++ Core and the hot-reloadable Lua Game Layer.

```mermaid
graph TB
    subgraph "User Project"
        Scripts[".lua scripts"]
        Assets["Textures/Assets"]
    end

    subgraph "Development Tools"
        Watcher["File Watcher"]
        Editor["ImGui Editor"]
        Hierarchy["Scene Hierarchy"]
        Inspector["Inspector"]
    end

    subgraph "Levi Engine (C++20)"
        Core["Engine Core"]
        LuaMgr["Lua Manager (sol2)"]
        AssetMgr["Asset Manager"]
        ECS["Flecs ECS (v4)"]
        Renderer["SDL3 Renderer"]
    end

    Watcher -.->|"Trigger Reload"| LuaMgr
    Scripts -->|Load| LuaMgr
    Assets -->|Load| AssetMgr
    
    LuaMgr -->|"Update Systems"| ECS
    AssetMgr -->|"Provide Textures"| Renderer
    
    ECS -->|"Entity Data"| Renderer
    
    Editor --> Hierarchy
    Editor --> Inspector
    Hierarchy -->|"Select"| ECS
    Inspector -->|"Modify"| ECS
    
    Renderer -->|"Render Viewport"| Editor
```

### 🔄 Hot-Reloading Workflow

Levi uses a **non-destructive reloading** strategy. When a script is modified, the engine re-executes the Lua code while keeping the existing ECS world (entities and their components) intact.

```mermaid
sequenceDiagram
    participant User
    participant Watcher as File System Watcher
    participant Manager as Lua Script Manager
    participant State as sol::state (Lua VM)
    participant ECS as Flecs World

    User->>User: Modify movement.lua (Change speed)
    User->>Watcher: Save File
    Watcher->>Manager: Trigger "onFileChanged"
    
    rect rgb(40, 40, 40)
        Note over Manager, State: Hot-Reload Cycle
        Manager->>State: Call old "onShutdown()"
        Manager->>State: Reload script file & Re-execute
        Manager->>State: Call new "onInit()"
    end

    Manager->>ECS: Persistent Entity Data Remains!
    
    loop Every Frame
        Manager->>State: Call "onUpdate(deltaTime)"
        State->>ECS: Update Component Data (New Speed)
    end
```

---

## 📜 Scripting Examples

This is how you declare a component/system in `lua`. Thanks to hot-reloading, you can change movement speed or logic and see the results immediately in the Game Viewport.

`ECS.createEntity(name)` creates a new script-owned entity and returns `nil` if that root name already exists.
Use `ECS.findEntity(name)` to access an existing entity without taking ownership. `ECS.deleteEntity(id)` returns `true`
only when the calling script owns that entity; Stop and hot reload likewise clean up only that script's entities.

```lua
-- Demo Lua Script for Levi Engine
print("=== Levi Lua Script Loaded ===")

entities = {}

function onInit()
    local player = ECS.createEntity("Player")
    if not player then return end -- The name is already in use.
    ECS.addPosition(player, 400, 300)
    ECS.addSprite(player, "assets/player.jpg", 100, 100)
    entities.player = player
end

local time = 0
function onUpdate(deltaTime)
    time = time + deltaTime
    
    if entities.player then
        local radius = 100
        local speed = 3.0  -- Change this and save to see hot-reload!
        local x = 400 + math.cos(time * speed) * radius
        local y = 300 + math.sin(time * speed) * radius
        ECS.setPosition(entities.player, x, y)
    end
end
```

**Full Example Project**: [demo-project](projects/demo-project)

---

## 🛠️ Build Instructions

### Prerequisites
*   **C++20 Compiler:** (MSVC 2022, GCC 11+, or Clang 13+)
*   **CMake:** version 3.24 or higher.
*   **Ninja:** (Optional, but recommended for faster builds)

### 🪟 Windows (Visual Studio / Ninja)
```powershell
# Using the helper script
.\scripts\build.ps1
```

### 🐧 Linux (Ubuntu/Debian)
You can use the helper script to install dependencies automatically, or install them manually:

**Option A: Using the helper script**
```bash
chmod +x ./scripts/build.sh
./scripts/build.sh --deps  # Installs the packages listed below
./scripts/build.sh         # Builds the engine
```

**Option B: Manual installation**
The following packages are required for SDL3 and the engine:
```bash
sudo apt-get update
sudo apt-get install -y build-essential git cmake libx11-dev libxext-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libwayland-dev libxkbcommon-dev
./scripts/build.sh  # Then build the engine as usual
```

### 🍎 macOS
```bash
# 1. Install build tools (requires Homebrew)
chmod +x ./scripts/build.sh
./scripts/build.sh --deps

# 2. Build the engine
./scripts/build.sh
```

### 🛠️ Manual CMake Build (All Platforms)
If you prefer not to use the helper scripts:

1. **Configure:**
   ```bash
   cmake -B build -S . -DCMAKE_BUILD_TYPE=Debug
   ```
2. **Build:**
   ```bash
   cmake --build build --config Debug
   ```
   *Note: On Linux, ensure you have installed the system dependencies listed in the Linux section first.*

---

## 🎮 Editor workflow and runtime APIs

The editor now saves the active scene to `scenes/main.levscene.json`, can export
`scenes/main.levscene.bin`, and provides Play/Pause/Resume/Stop controls. Stop
restores the exact edit-time scene snapshot, so runtime changes are discarded.
Use Save Scene As (`Ctrl+Shift+S`) to name a JSON scene and Load Scene
(`Ctrl+L`) to choose a JSON or binary scene. After a scene is saved or loaded,
`Ctrl+S` writes back to that active file. Scene files load with one click in
the Project Explorer tree, or with a double-click in its file grid.
Lua files and component schemas are prepared in Edit mode, while `onInit` runs
when Play starts. Stop calls `onStop`/`onShutdown`, removes entities created by
scripts during the run, and then restores the edit-time snapshot.

Assets can be dragged from the Project Explorer into Sprite or Lua `AssetPath`
fields in the Inspector. Image assets display cached thumbnails.

Lua scripts can read input and drive Box2D rigid bodies. Engine positions and
velocities use pixels, while forces and impulses use Box2D's Newton units:

```lua
function onUpdate(deltaTime)
    if Input.isKeyDown("W") then
        -- Move an entity using ECS.getPosition / ECS.setPosition.
    end

    local mouse = Input.getMousePosition()
    if Input.isKeyPressed("SPACE") then
        Physics.applyImpulse(player, 0, -1.8)
    end

    if Physics.beganContact(player, ground) then
        Camera.shake(0.35, 0.15)
    end
end

-- A dynamic body needs Position2D and at least one collider.
ECS.addAABBCollider(player, 64, 64)
ECS.addRigidBody(player, RigidBodyType2D.Dynamic)

ECS.addAABBCollider(ground, 800, 40)
ECS.addRigidBody(ground, RigidBodyType2D.Static)
```

The runtime uses a fixed 60 Hz Box2D step with four solver substeps. It supports
static, kinematic, and dynamic bodies, gravity, damping, material density,
friction/restitution, sensors, collision filters, continuous bodies, forces,
impulses, and begin/end/current contact queries. `RigidBody2D` is editable in
the Inspector and persists in both JSON and binary scenes. Runtime handles stay
outside scene data and are rebuilt safely on Play, Stop, and scene changes.

The demo project includes `scripts/physics_demo.lua`: press Play to spawn a
floor, box, and ball; press Space to apply an upward impulse to the ball.

### Lua language server

Loading a project regenerates LuaLS metadata in both the project root and its
`scripts` directory. You can therefore open either folder in a code editor with
the Lua Language Server installed and get completion/diagnostics for `ECS`,
`Input`, `Physics`, and Levi component types. The generated definitions live in
`scripts/levi-api`; they are metadata only and are not loaded by the game.

Levi Editor currently opens `.lua` files in the system's external code editor;
the embedded Project Explorer is not itself a text editor or LSP client.

Input exposes `isKeyDown`, `isKeyPressed`, `isKeyReleased`,
`isMouseButtonDown`, `isMouseButtonPressed`, and `getMousePosition`.
Physics also exposes entity `overlaps`, numeric `overlapsAABB` and
`overlapsCircle` helpers for lightweight tests that do not require a rigid body.

Runtime scene changes are queued until the current Lua/Flecs update has
finished, so they are safe to request from `onUpdate` or a Lua system:

```lua
if levelComplete then
    Scene.load("scenes/level_2.levscene.json")
end

function onSceneUnload(previousPath)
    print("Leaving " .. previousPath)
end

function onSceneLoaded(newPath)
    print("Entered " .. newPath)
end

function onSceneLoadFailed(path, message)
    print("Could not load " .. path .. ": " .. message)
end
```

`Scene.current()` returns the active project-relative path and
`Scene.reload()` queues it again. Runtime paths must stay inside the active
project. Stopping Play still restores the scene and active path captured when
Play began.

### 2D camera

Add `Position2D` and `Camera2D` to an entity from the Inspector, or create one
from Lua. An active camera treats its position as the world point at the center
of the viewport. Without an active camera, rendering keeps the original
screen-space behavior.

```lua
local camera = ECS.createEntity("MainCamera")
if not camera then camera = ECS.findEntity("MainCamera") end
ECS.addPosition(camera, 0, 0)
ECS.addCamera(camera, 1.0)
Camera.setActive(camera)

function onUpdate(dt)
    local speed = 300 * dt
    if Input.isKeyDown("A") then Camera.move(-speed, 0) end
    if Input.isKeyDown("D") then Camera.move(speed, 0) end
end

-- Intensity and duration in seconds.
Camera.shake(1.0, 0.35)
Camera.setZoom(2.0)
```

`Camera.getActive`, `Camera.setPosition`, `Camera.getZoom`, and
`ECS.getCamera` are also available. Shake runtime state is intentionally not
saved; scene files persist zoom, active state, and maximum shake offset/angle.

## 📂 Project Structure
*   **`engine/`**: Core engine logic (ECS, Rendering, Assets, Lua integration).
*   **`editor/`**: Studio GUI and developer tools (Inspector, Hierarchy).
*   **`projects/`**: User game projects and assets.
*   **`third_party/`**: External libraries (SDL3, Flecs, Box2D, Lua, sol2, ImGui).
*   **`bin/`**: Compiled executables and binaries.

---

## 📄 License
This project is licensed under the MIT License - see the [LICENSE](LICENSE) file for details.
