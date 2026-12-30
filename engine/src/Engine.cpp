#include "Levi/Engine.h"
#include "Levi/ComponentRegistry.h"
#include "Levi/Input.h"
#include "Levi/Modules.h"
#include "Levi/Physics2D.h"
#include "Levi/SceneSerializer.h"
#include "Levi/ScriptComponent.h"
#include "Levi/SystemManager.h"
#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>
#include <iostream>
#include <system_error>

namespace {
    bool reportSceneError(std::string* error, const std::string& message) {
        if (error) *error = message;
        return false;
    }
} // namespace

namespace Levi {
    EngineCore::EngineCore() : isRunning_(false), window_(nullptr), renderer_(nullptr), viewportTexture_(nullptr) {
        std::cout << "[Levi Engine] Constructed." << std::endl;
    }

    EngineCore::~EngineCore() {
        shutdown();
    }

    bool EngineCore::openProject(const std::filesystem::path& projectPath, std::string* error) {
        std::error_code statusError;
        if (projectPath.empty() || !std::filesystem::exists(projectPath, statusError) || statusError ||
            !std::filesystem::is_directory(projectPath, statusError) || statusError) {
            return reportSceneError(error, "project directory does not exist: " + projectPath.string());
        }

        std::error_code pathError;
        std::filesystem::path normalizedPath = std::filesystem::weakly_canonical(projectPath, pathError);
        if (pathError || normalizedPath.empty()) normalizedPath = projectPath.lexically_normal();

        std::cout << "[Levi Engine] Staging project: " << normalizedPath << std::endl;

        // Stage and validate the new project in an isolated world/Lua VM first so
        // any initialization or script error leaves the currently open project intact.
        {
            flecs::world stagingWorld;
            LuaScriptManager stagingLua;
            if (!stagingLua.init(normalizedPath.string(), &stagingWorld)) {
                const std::string detail =
                    stagingLua.getLastError().empty() ? "failed to initialize Lua scripts" : stagingLua.getLastError();
                std::cerr << "[Levi Engine] Project staging failed for " << normalizedPath << ": " << detail
                          << std::endl;
                return reportSceneError(error, detail);
            }
        }

        if (playState_ != PlayState::Edit) {
            stop();
        }

        // Commit: unload all state from the previous project before activating the new one.
        unloadProject();

        projectPath_ = normalizedPath;
        assetManager_.setBasePath(projectPath_.string());

        if (!luaScriptManager_.init(projectPath_.string(), &world_)) {
            const std::string detail = luaScriptManager_.getLastError().empty() ? "failed to initialize Lua scripts"
                                                                                : luaScriptManager_.getLastError();
            unloadProject();
            return reportSceneError(error, detail);
        }

        std::cout << "[Levi Engine] Opened project: " << projectPath_ << std::endl;
        return true;
    }

    bool EngineCore::loadProject(const std::string& projectPath) {
        return openProject(std::filesystem::path(projectPath));
    }

    void EngineCore::unloadProject() {
        std::cout << "[Levi Engine] Unloading project..." << std::endl;
        if (playState_ != PlayState::Edit) {
            luaScriptManager_.stopRuntime();
            playState_ = PlayState::Edit;
        }
        luaScriptManager_.shutdown();
        SceneSerializer::clearScene(world_);
        getScriptComponentRegistry().clear();
        clearScriptSchemaEntities(world_);
        Physics2D::reset(world_);
        assetManager_.clear();
        assetManager_.setBasePath({});
        editSceneSnapshot_.clear();
        currentScenePath_.clear();
        editScenePathSnapshot_.clear();
        projectPath_.clear();
    }

    void EngineCore::setCurrentScenePath(const std::filesystem::path& scenePath) {
        currentScenePath_ = scenePath.lexically_normal();

        std::error_code relativeError;
        const auto relative = std::filesystem::relative(currentScenePath_, projectPath_, relativeError);
        const bool outsideProject =
            relativeError || relative.empty() || (!relative.begin()->empty() && *relative.begin() == "..");
        luaScriptManager_.setCurrentScenePath(outsideProject ? currentScenePath_.generic_string()
                                                             : relative.generic_string());
    }

    bool EngineCore::loadScene(const std::filesystem::path& scenePath, std::string* error) {
        const std::string filename = scenePath.filename().string();
        bool loaded = false;
        if (filename.ends_with(".levscene.json")) {
            loaded = SceneSerializer::loadJson(world_, scenePath, error);
        } else if (filename.ends_with(".levscene.bin")) {
            loaded = SceneSerializer::loadBinary(world_, scenePath, error);
        } else {
            return reportSceneError(error, "unsupported scene format: " + scenePath.string());
        }

        if (loaded) {
            Physics2D::reset(world_);
            setCurrentScenePath(scenePath);
        }
        return loaded;
    }

    void EngineCore::play() {
        if (playState_ == PlayState::Paused) {
            resume();
            return;
        }
        if (playState_ != PlayState::Edit) return;
        editSceneSnapshot_ = SceneSerializer::toJson(world_);
        editScenePathSnapshot_ = currentScenePath_;
        Physics2D::reset(world_);
        playState_ = PlayState::Playing;
        luaScriptManager_.startRuntime();
    }

    void EngineCore::pause() {
        if (playState_ == PlayState::Playing) playState_ = PlayState::Paused;
    }

    void EngineCore::resume() {
        if (playState_ == PlayState::Paused) playState_ = PlayState::Playing;
    }

    void EngineCore::stop() {
        if (playState_ == PlayState::Edit) return;
        luaScriptManager_.stopRuntime();
        std::string error;
        if (!editSceneSnapshot_.empty() && !SceneSerializer::fromJson(world_, editSceneSnapshot_, &error)) {
            std::cerr << "[Editor] Failed to restore edit scene: " << error << std::endl;
        }
        Physics2D::reset(world_);
        currentScenePath_ = editScenePathSnapshot_;
        if (!currentScenePath_.empty())
            setCurrentScenePath(currentScenePath_);
        else
            luaScriptManager_.setCurrentScenePath({});
        editSceneSnapshot_.clear();
        editScenePathSnapshot_.clear();
        playState_ = PlayState::Edit;
    }

    void EngineCore::processPendingSceneLoad() {
        auto request = luaScriptManager_.takePendingSceneLoad();
        if (!request || request->empty() || playState_ == PlayState::Edit) return;

        std::filesystem::path requestedPath(*request);
        if (!requestedPath.is_absolute()) requestedPath = projectPath_ / requestedPath;

        std::error_code pathError;
        const auto resolved = std::filesystem::weakly_canonical(requestedPath, pathError);
        if (pathError) {
            const std::string message = "cannot resolve scene path: " + requestedPath.string();
            std::cerr << "[Scene] " << message << std::endl;
            luaScriptManager_.callFunction("onSceneLoadFailed", *request, message);
            return;
        }

        const auto relative = resolved.lexically_relative(projectPath_);
        if (relative.empty() || (!relative.begin()->empty() && *relative.begin() == "..")) {
            const std::string message = "runtime scene must be inside the active project: " + resolved.string();
            std::cerr << "[Scene] " << message << std::endl;
            luaScriptManager_.callFunction("onSceneLoadFailed", *request, message);
            return;
        }

        const std::string filename = resolved.filename().string();
        if ((!filename.ends_with(".levscene.json") && !filename.ends_with(".levscene.bin")) ||
            !std::filesystem::is_regular_file(resolved)) {
            const std::string message =
                "runtime scene does not exist or has an unsupported format: " + resolved.string();
            std::cerr << "[Scene] " << message << std::endl;
            luaScriptManager_.callFunction("onSceneLoadFailed", *request, message);
            return;
        }

        const std::string previousScene = luaScriptManager_.getCurrentScenePath();
        luaScriptManager_.callFunction("onSceneUnload", previousScene);

        std::string error;
        if (!loadScene(resolved, &error)) {
            std::cerr << "[Scene] Runtime load failed: " << error << std::endl;
            luaScriptManager_.callFunction("onSceneLoadFailed", *request, error);
            return;
        }

        std::cout << "[Scene] Runtime scene loaded: " << resolved << std::endl;
        luaScriptManager_.callFunction("onSceneLoaded", luaScriptManager_.getCurrentScenePath());
    }

    bool EngineCore::createViewportTexture(int width, int height) {
        // Tạo texture có thể dùng làm đích đến để vẽ (TARGET)
        SDL_Texture* texture =
            SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, width, height);
        if (!texture) {
            std::cerr << "SDL_CreateTexture (Viewport) Error: " << SDL_GetError() << std::endl;
            return false;
        }

        if (viewportTexture_) SDL_DestroyTexture(viewportTexture_);
        viewportTexture_ = texture;
        return true;
    }

    bool EngineCore::completeInitStage(EngineInitStage stage, const EngineConfig& config) {
        if (config.FailAfterStage != stage) return true;
        std::cerr << "[Levi Engine] Injected initialization failure after stage " << static_cast<int>(stage) << '.'
                  << std::endl;
        shutdown();
        return false;
    }

    bool EngineCore::init(const EngineConfig& config) {
        shutdown();
        std::cout << "[Levi Engine] Initializing SDL3..." << std::endl;

        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
            std::cerr << "SDL_Init Error: " << SDL_GetError() << std::endl;
            return false;
        }
        sdlInitialized_ = true;
        if (!completeInitStage(EngineInitStage::Sdl, config)) return false;

        window_ =
            SDL_CreateWindow(config.WindowTitle.c_str(), config.WindowWidth, config.WindowHeight, SDL_WINDOW_RESIZABLE);

        if (!window_) {
            std::cerr << "SDL_CreateWindow Error: " << SDL_GetError() << std::endl;
            shutdown();
            return false;
        }
        if (!completeInitStage(EngineInitStage::Window, config)) return false;

        renderer_ = SDL_CreateRenderer(window_, nullptr); // nullptr to auto-select driver
        if (!renderer_) {
            std::cerr << "SDL_CreateRenderer Error: " << SDL_GetError() << std::endl;
            shutdown();
            return false;
        }
        if (!completeInitStage(EngineInitStage::Renderer, config)) return false;

        // Create virtual screen for Viewport (Default 1920x1080 for good resolution)
        if (!createViewportTexture(1920, 1080)) {
            shutdown();
            return false;
        }
        if (!completeInitStage(EngineInitStage::ViewportTexture, config)) return false;

        setupSystems();

        assetManager_.init(renderer_);

        std::cout << "[Levi Engine] Initialized Successfully." << std::endl;
        isRunning_ = true;
        return true;
    }

    void EngineCore::setupSystems() {
        // Register Renderer and AssetManager pointers into ECS World as Singletons
        world_.set<RendererRef>({renderer_});
        world_.set<AssetManagerRef>({&assetManager_});
        (void)getComponentRegistry(world_);

        world_.import<TransformModule>();
        world_.import<PhysicsModule>();
        world_.import<RenderModule>();

        std::cout << "[Levi Engine] Systems Registered." << std::endl;
    }

    void EngineCore::executeLuaSystems() {
        luaScriptManager_.executeSystems();
    }

    bool EngineCore::pollEvents(const std::function<void(const SDL_Event&)>& eventObserver) {
        if (!isRunning_) return false;
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (eventObserver) eventObserver(event);
            if (event.type == SDL_EVENT_QUIT) {
                isRunning_ = false;
            }
        }
        Input::instance().update();
        return isRunning_;
    }

    void EngineCore::updateSimulation() {
        // 1. Hot-reload check (edit & play)
        luaScriptManager_.checkForChanges();

        // 2. Simulation scripts & Lua systems (only in Playing state)
        if (playState_ == PlayState::Playing) {
            world_.defer_begin();
            luaScriptManager_.callFunction("onUpdate", world_.delta_time());
            if (!luaScriptManager_.hasPendingSceneLoad()) executeLuaSystems();
            world_.defer_end();
        }

        // 3. Safe scene-transition phase outside Flecs queries/defer scopes
        if (luaScriptManager_.isRuntimeActive() && luaScriptManager_.hasPendingSceneLoad()) {
            processPendingSceneLoad();
        }

        world_.set_time_scale(playState_ == PlayState::Playing ? 1.0f : 0.0f);
    }

    void EngineCore::renderViewport() {
        if (!renderer_ || !viewportTexture_) return;
        SDL_SetRenderTarget(renderer_, viewportTexture_);
        SDL_SetRenderDrawColor(renderer_, 20, 20, 20, 255);
        SDL_RenderClear(renderer_);

        world_.progress();

        SDL_SetRenderTarget(renderer_, nullptr);
    }

    void EngineCore::runStandalone() {
        if (!isRunning_) return;
        std::cout << "[Levi Engine] Running Standalone Loop..." << std::endl;

        while (pollEvents()) {
            updateSimulation();
            renderViewport();

            SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
            SDL_RenderClear(renderer_);
            if (viewportTexture_) {
                SDL_RenderTexture(renderer_, viewportTexture_, nullptr, nullptr);
            }
            SDL_RenderPresent(renderer_);
        }
    }

    void EngineCore::shutdown() {
        isRunning_ = false;

        // Lua callbacks must be released while their world is still alive.
        unloadProject();

        // Every cached texture is owned by renderer_, so release the cache first.
        assetManager_.shutdown();

        if (viewportTexture_) {
            SDL_DestroyTexture(viewportTexture_);
            viewportTexture_ = nullptr;
        }

        if (renderer_) {
            SDL_DestroyRenderer(renderer_);
            renderer_ = nullptr;
        }
        if (window_) {
            SDL_DestroyWindow(window_);
            window_ = nullptr;
        }
        if (sdlInitialized_) {
            SDL_Quit();
            sdlInitialized_ = false;
        }
    }
} // namespace Levi
