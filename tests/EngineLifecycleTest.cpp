#include "Levi/Engine.h"

#include "imgui.h"
#include <SDL3/SDL.h>

#include <array>
#include <chrono>
#include <filesystem>
#include <string>

namespace {
    struct TemporaryFile {
        std::filesystem::path path;

        ~TemporaryFile() {
            std::error_code error;
            std::filesystem::remove(path, error);
        }
    };

    bool isClean(const Levi::EngineCore& engine) {
        return engine.getRenderer() == nullptr && engine.getViewportTexture() == nullptr &&
               engine.getAssetManager().getRenderer() == nullptr && engine.getAssetManager().textureCount() == 0 &&
               ImGui::GetCurrentContext() == nullptr && SDL_WasInit(0) == 0;
    }
} // namespace

int main() {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "software");

    constexpr std::array failureStages = {
        Levi::EngineInitStage::Sdl,
        Levi::EngineInitStage::Window,
        Levi::EngineInitStage::Renderer,
        Levi::EngineInitStage::ViewportTexture,
        Levi::EngineInitStage::ImGuiContext,
        Levi::EngineInitStage::ImGuiPlatformBackend,
        Levi::EngineInitStage::ImGuiRendererBackend,
    };

    for (const auto stage : failureStages) {
        Levi::EngineCore engine;
        Levi::EngineConfig config;
        config.FailAfterStage = stage;
        if (engine.init(config)) return 1;
        if (!isClean(engine)) return 2;
        engine.shutdown();
        engine.shutdown();
        if (!isClean(engine)) return 3;
    }

    Levi::EngineCore engine;
    if (!engine.init({})) return 4;
    if (!engine.getRenderer() || !engine.getViewportTexture()) return 5;
    if (engine.getAssetManager().getRenderer() != engine.getRenderer()) return 6;

    const auto uniqueSuffix = std::chrono::steady_clock::now().time_since_epoch().count();
    TemporaryFile textureFile{std::filesystem::temp_directory_path() /
                              ("levi-engine-lifecycle-" + std::to_string(uniqueSuffix) + ".bmp")};
    SDL_Surface* surface = SDL_CreateSurface(2, 2, SDL_PIXELFORMAT_RGBA32);
    if (!surface) return 7;
    const bool surfaceFilled = SDL_FillSurfaceRect(surface, nullptr, SDL_MapSurfaceRGBA(surface, 255, 0, 0, 255));
    const bool surfaceSaved = surfaceFilled && SDL_SaveBMP(surface, textureFile.path.string().c_str());
    SDL_DestroySurface(surface);
    if (!surfaceSaved) return 8;
    if (!engine.getAssetManager().loadTexture(textureFile.path.string())) return 9;
    if (engine.getAssetManager().textureCount() != 1) return 10;

    engine.shutdown();
    engine.shutdown();
    if (!isClean(engine)) return 11;

    // A fully shut-down instance must also support clean re-initialization.
    if (!engine.init({})) return 12;
    engine.shutdown();
    return isClean(engine) ? 0 : 13;
}
