#pragma once

#include <cstddef>
#include <string>
#include <unordered_map>

struct SDL_Renderer;
struct SDL_Texture;

namespace Levi {

    // Normalizes an asset path so paths inside projectPath become clean generic
    // project-relative paths, while external absolute paths are preserved.
    std::string normalizeProjectAssetPath(const std::string& rawPath, const std::string& projectPath);

    class AssetManager {
    public:
        AssetManager() = default;
        ~AssetManager();

        // Initializes the AssetManager with a renderer
        void init(SDL_Renderer* renderer);
        void shutdown();

        // Set the base path for relative asset resolution
        void setBasePath(const std::string& path) { basePath_ = path; }
        const std::string& getBasePath() const { return basePath_; }

        // Loads a texture from file. Returns existing one if already loaded.
        SDL_Texture* loadTexture(const std::string& path);

        // Removes a texture from memory
        void unloadTexture(const std::string& path);

        // Clears all loaded assets
        void clear();

        SDL_Renderer* getRenderer() const { return renderer_; }
        std::size_t textureCount() const { return textures_.size(); }

    private:
        std::string canonicalKey(const std::string& path) const;
        std::string resolveDiskPath(const std::string& key) const;

        SDL_Renderer* renderer_ = nullptr;
        std::string basePath_;
        std::unordered_map<std::string, SDL_Texture*> textures_;
    };

} // namespace Levi
