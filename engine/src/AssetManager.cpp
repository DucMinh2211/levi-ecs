#include "Levi/AssetManager.h"
#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>
#include <cctype>
#include <filesystem>
#include <iostream>
#include <optional>
#include <system_error>
#include <vector>

namespace Levi {

    namespace {

        bool pathComponentEquals(const std::string& first, const std::string& second) {
#ifdef _WIN32
            if (first.size() != second.size()) return false;
            for (std::size_t i = 0; i < first.size(); ++i) {
                const auto a = static_cast<unsigned char>(first[i]);
                const auto b = static_cast<unsigned char>(second[i]);
                if (std::tolower(a) != std::tolower(b)) return false;
            }
            return true;
#else
            return first == second;
#endif
        }

        std::filesystem::path normalizeFilesystemPath(const std::filesystem::path& input) {
            std::error_code ec;
            auto canonical = std::filesystem::weakly_canonical(input, ec);
            if (!ec && !canonical.empty()) return canonical;

            auto abs = std::filesystem::absolute(input, ec);
            if (!ec && !abs.empty()) return abs.lexically_normal();
            return input.lexically_normal();
        }

        std::vector<std::string> splitNormalizedComponents(const std::filesystem::path& path) {
            std::vector<std::string> parts;
            for (const auto& part : path) {
                const std::string token = part.string();
                if (token.empty() || token == ".") continue;
                parts.push_back(token);
            }
            return parts;
        }

        std::optional<std::string> relativeIfInsideProject(const std::filesystem::path& candidate,
                                                           const std::vector<std::string>& projectParts) {
            if (projectParts.empty()) return std::nullopt;
            const auto candidateParts = splitNormalizedComponents(candidate);
            if (candidateParts.size() <= projectParts.size()) return std::nullopt;

            for (std::size_t i = 0; i < projectParts.size(); ++i) {
                if (!pathComponentEquals(candidateParts[i], projectParts[i])) return std::nullopt;
            }

            std::string relative;
            for (std::size_t i = projectParts.size(); i < candidateParts.size(); ++i) {
                if (!relative.empty()) relative.push_back('/');
                relative += candidateParts[i];
            }
            return relative;
        }

    } // namespace

    std::string normalizeProjectAssetPath(const std::string& rawPath, const std::string& projectPath) {
        if (rawPath.empty()) return {};
        if (projectPath.empty()) {
            const std::filesystem::path inputPath(rawPath);
            return inputPath.is_absolute() ? rawPath : inputPath.lexically_normal().generic_string();
        }

        const std::filesystem::path inputPath(rawPath);
        const std::filesystem::path normalizedProject = normalizeFilesystemPath(std::filesystem::path(projectPath));
        const auto projectParts = splitNormalizedComponents(normalizedProject);

        if (inputPath.is_absolute()) {
            const auto normalizedInput = normalizeFilesystemPath(inputPath);
            if (auto rel = relativeIfInsideProject(normalizedInput, projectParts)) {
                return *rel;
            }
            return rawPath;
        }

        const auto combined = normalizeFilesystemPath(normalizedProject / inputPath);
        if (auto rel = relativeIfInsideProject(combined, projectParts)) {
            return *rel;
        }
        return inputPath.lexically_normal().generic_string();
    }

    AssetManager::~AssetManager() {
        shutdown();
    }

    void AssetManager::init(SDL_Renderer* renderer) {
        if (renderer_ != renderer) clear();
        renderer_ = renderer;
    }

    void AssetManager::shutdown() {
        clear();
        renderer_ = nullptr;
    }

    std::string AssetManager::canonicalKey(const std::string& path) const {
        return normalizeProjectAssetPath(path, basePath_);
    }

    std::string AssetManager::resolveDiskPath(const std::string& key) const {
        const std::filesystem::path fsPath(key);
        if (fsPath.is_relative() && !basePath_.empty()) {
            return (std::filesystem::path(basePath_) / fsPath).lexically_normal().string();
        }
        return key;
    }

    SDL_Texture* AssetManager::loadTexture(const std::string& path) {
        if (path.empty()) return nullptr;

        const std::string key = canonicalKey(path);
        if (auto it = textures_.find(key); it != textures_.end()) {
            return it->second;
        }

        if (!renderer_) {
            std::cerr << "[AssetManager] Renderer not initialized." << std::endl;
            return nullptr;
        }

        const std::string diskPath = resolveDiskPath(key);
        SDL_Surface* surface = IMG_Load(diskPath.c_str());
        if (!surface) {
            std::cerr << "[AssetManager] Failed to load image: " << diskPath << " - " << SDL_GetError() << std::endl;
            return nullptr;
        }

        SDL_Texture* texture = SDL_CreateTextureFromSurface(renderer_, surface);
        SDL_DestroySurface(surface);

        if (!texture) {
            std::cerr << "[AssetManager] Failed to create texture: " << diskPath << " - " << SDL_GetError()
                      << std::endl;
            return nullptr;
        }

        textures_[key] = texture;
        std::cout << "[AssetManager] Texture loaded: " << key << std::endl;
        return texture;
    }

    void AssetManager::unloadTexture(const std::string& path) {
        const std::string key = canonicalKey(path);
        auto it = textures_.find(key);
        if (it != textures_.end()) {
            SDL_DestroyTexture(it->second);
            textures_.erase(it);
            std::cout << "[AssetManager] Texture unloaded: " << key << std::endl;
        }
    }

    void AssetManager::clear() {
        for (auto& pair : textures_) {
            SDL_DestroyTexture(pair.second);
        }
        textures_.clear();
    }

} // namespace Levi
