#pragma once

#include "Levi/Engine.h"

#include <functional>

struct ImGuiContext;

namespace Levi {

    enum class EditorInitStage { None, ImGuiContext, ImGuiPlatformBackend, ImGuiRendererBackend };

    class EditorHost {
    public:
        EditorHost() = default;
        ~EditorHost();

        bool init(EngineCore& engine, EditorInitStage failAfterStage = EditorInitStage::None);
        void shutdown();

        void run(EngineCore& engine, const std::function<void()>& uiCallback);

        bool isFirstFrame() const { return firstFrame_; }
        void clearFirstFrame() { firstFrame_ = false; }
        bool isInitialized() const { return initialized_; }

    private:
        void beginFrame();
        void endFrame(SDL_Renderer* renderer);
        bool completeInitStage(EditorInitStage stage, EditorInitStage failAfterStage);

        ImGuiContext* imguiContext_ = nullptr;
        ImGuiContext* previousImGuiContext_ = nullptr;
        bool platformBackendInitialized_ = false;
        bool rendererBackendInitialized_ = false;
        bool initialized_ = false;
        bool firstFrame_ = true;
    };

} // namespace Levi
