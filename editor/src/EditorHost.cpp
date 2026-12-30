#include "EditorHost.h"

#include <SDL3/SDL.h>
#include <backends/imgui_impl_sdl3.h>
#include <backends/imgui_impl_sdlrenderer3.h>
#include <imgui.h>
#include <iostream>

namespace Levi {

    EditorHost::~EditorHost() {
        shutdown();
    }

    bool EditorHost::completeInitStage(EditorInitStage stage, EditorInitStage failAfterStage) {
        if (failAfterStage != stage) return true;
        std::cerr << "[EditorHost] Injected initialization failure after stage " << static_cast<int>(stage) << '.'
                  << std::endl;
        shutdown();
        return false;
    }

    bool EditorHost::init(EngineCore& engine, EditorInitStage failAfterStage) {
        shutdown();

        SDL_Window* window = engine.getWindow();
        SDL_Renderer* renderer = engine.getRenderer();
        if (!window || !renderer) {
            std::cerr << "[EditorHost] Engine window and renderer must be initialized before EditorHost." << std::endl;
            return false;
        }

        IMGUI_CHECKVERSION();
        previousImGuiContext_ = ImGui::GetCurrentContext();
        imguiContext_ = ImGui::CreateContext();
        if (!imguiContext_) {
            std::cerr << "[EditorHost] ImGui::CreateContext failed." << std::endl;
            shutdown();
            return false;
        }
        if (!completeInitStage(EditorInitStage::ImGuiContext, failAfterStage)) return false;

        ImGuiIO& io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        ImGui::StyleColorsDark();

        if (!ImGui_ImplSDL3_InitForSDLRenderer(window, renderer)) {
            std::cerr << "[EditorHost] ImGui SDL platform backend initialization failed." << std::endl;
            shutdown();
            return false;
        }
        platformBackendInitialized_ = true;
        if (!completeInitStage(EditorInitStage::ImGuiPlatformBackend, failAfterStage)) return false;

        if (!ImGui_ImplSDLRenderer3_Init(renderer)) {
            std::cerr << "[EditorHost] ImGui SDL renderer backend initialization failed." << std::endl;
            shutdown();
            return false;
        }
        rendererBackendInitialized_ = true;
        if (!completeInitStage(EditorInitStage::ImGuiRendererBackend, failAfterStage)) return false;

        initialized_ = true;
        firstFrame_ = true;
        return true;
    }

    void EditorHost::beginFrame() {
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        // Dockspace fills the main viewport so editor panels dock consistently.
        ImGui::DockSpaceOverViewport(ImGui::GetID("MainDockSpace"), ImGui::GetMainViewport());
    }

    void EditorHost::endFrame(SDL_Renderer* renderer) {
        ImGui::Render();
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
    }

    void EditorHost::run(EngineCore& engine, const std::function<void()>& uiCallback) {
        if (!initialized_ || !engine.isRunning()) return;

        std::cout << "[EditorHost] Running Editor Main Loop..." << std::endl;

        while (engine.pollEvents([](const SDL_Event& event) { ImGui_ImplSDL3_ProcessEvent(&event); })) {
            // 1. Edit / Simulation / Scene-Transition phase
            engine.updateSimulation();

            // 2. Game viewport render phase
            engine.renderViewport();

            // 3. Editor UI render phase
            SDL_Renderer* renderer = engine.getRenderer();
            SDL_SetRenderDrawColor(renderer, 33, 33, 33, 255);
            SDL_RenderClear(renderer);

            beginFrame();
            if (uiCallback) {
                auto& world = engine.getWorld();
                world.defer_begin();
                uiCallback();
                world.defer_end();
            }
            endFrame(renderer);

            SDL_RenderPresent(renderer);
        }
    }

    void EditorHost::shutdown() {
        initialized_ = false;

        if (imguiContext_) {
            ImGui::SetCurrentContext(imguiContext_);
        }
        if (rendererBackendInitialized_) {
            ImGui_ImplSDLRenderer3_Shutdown();
            rendererBackendInitialized_ = false;
        }
        if (platformBackendInitialized_) {
            ImGui_ImplSDL3_Shutdown();
            platformBackendInitialized_ = false;
        }
        if (imguiContext_) {
            ImGui::DestroyContext(imguiContext_);
            imguiContext_ = nullptr;
            ImGui::SetCurrentContext(previousImGuiContext_);
            previousImGuiContext_ = nullptr;
        }
    }

} // namespace Levi
