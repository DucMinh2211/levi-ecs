#pragma once

#include "AssetManager.h"
#include "Components.h"
#include "LuaScriptManager.h"
#include <filesystem>
#include <flecs.h>
#include <functional>
#include <string>

// Forward declarations to avoid including SDL3 in public headers.
struct SDL_Window;
struct SDL_Renderer;
struct SDL_Texture;
union SDL_Event;

namespace Levi {
    enum class PlayState { Edit, Playing, Paused };

    enum class EngineInitStage { None, Sdl, Window, Renderer, ViewportTexture };

    struct EngineConfig {
        std::string WindowTitle = "Levi Engine";
        int WindowWidth = 1280;
        int WindowHeight = 720;
        // Test hook used to verify rollback after each successful runtime stage.
        EngineInitStage FailAfterStage = EngineInitStage::None;
    };

    class EngineCore {
    public:
        EngineCore();
        ~EngineCore();

        bool init(const EngineConfig& config);
        void shutdown();

        // Explicit runtime frame phases (usable by both standalone players and EditorHost):
        // 1. Poll platform events and update Input state. Returns false when quit is requested.
        bool pollEvents(const std::function<void(const SDL_Event&)>& eventObserver = nullptr);
        // 2. Edit/Simulation + Scene-Transition phase (hot reload, Lua onUpdate/systems, queued scene loads).
        void updateSimulation();
        // 3. Render phase: renders the active ECS world into viewportTexture_ and restores main target.
        void renderViewport();
        // Convenience standalone runtime loop without any editor/ImGui dependency.
        void runStandalone();

        void requestQuit() { isRunning_ = false; }
        bool isRunning() const { return isRunning_; }

        // Project management
        bool openProject(const std::filesystem::path& projectPath, std::string* error = nullptr);
        bool loadProject(const std::string& projectPath);
        void unloadProject();
        const std::filesystem::path& getProjectPath() const { return projectPath_; }
        bool loadScene(const std::filesystem::path& scenePath, std::string* error = nullptr);
        void setCurrentScenePath(const std::filesystem::path& scenePath);
        const std::filesystem::path& getCurrentScenePath() const { return currentScenePath_; }

        void play();
        void pause();
        void resume();
        void stop();
        PlayState getPlayState() const { return playState_; }

        // Getters
        flecs::world& getWorld() { return world_; }
        SDL_Window* getWindow() { return window_; }
        SDL_Window* getWindow() const { return window_; }
        SDL_Renderer* getRenderer() { return renderer_; }
        SDL_Renderer* getRenderer() const { return renderer_; }
        SDL_Texture* getViewportTexture() { return viewportTexture_; }
        SDL_Texture* getViewportTexture() const { return viewportTexture_; }
        AssetManager& getAssetManager() { return assetManager_; }
        const AssetManager& getAssetManager() const { return assetManager_; }
        LuaScriptManager& getLuaScriptManager() { return luaScriptManager_; }
        SystemManager& getSystemManager() { return luaScriptManager_.getSystemManager(); }
        const SystemManager& getSystemManager() const { return luaScriptManager_.getSystemManager(); }
        ScriptComponentRegistry& getScriptComponentRegistry() { return Levi::getScriptComponentRegistry(world_); }

    private:
        void setupSystems();      // Initializes ECS Systems
        void executeLuaSystems(); // Executes Lua-defined systems
        void processPendingSceneLoad();
        bool createViewportTexture(int width, int height);
        bool completeInitStage(EngineInitStage stage, const EngineConfig& config);

        bool isRunning_;
        PlayState playState_ = PlayState::Edit;
        std::string editSceneSnapshot_;
        std::filesystem::path projectPath_;
        std::filesystem::path currentScenePath_;
        std::filesystem::path editScenePathSnapshot_;
        SDL_Window* window_;
        SDL_Renderer* renderer_;
        SDL_Texture* viewportTexture_; // Off-screen render target for the game viewport
        bool sdlInitialized_ = false;

        // Members are destroyed in reverse order of declaration.
        // world_ must be destroyed LAST so Lua callbacks and assets release first.
        flecs::world world_;
        AssetManager assetManager_;
        LuaScriptManager luaScriptManager_;
    };
} // namespace Levi
