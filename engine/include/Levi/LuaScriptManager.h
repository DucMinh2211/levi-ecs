#pragma once

#include "ScriptComponent.h"
#include "SystemManager.h"
#include <cstdint>
#include <filesystem>
#include <flecs.h>
#include <iostream>
#include <memory>
#include <optional>
#include <sol/sol.hpp>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Levi {

    struct ScriptInfo {
        std::string path;
        std::filesystem::file_time_type lastModified;
        bool loaded = false;
        std::string errorMessage;

        // Per-script environment and functions
        sol::environment env;
        sol::protected_function onInit;
        sol::protected_function onUpdate;
        sol::protected_function onShutdown;

        // Stable ownership token used by the ECS-side script ownership marker.
        std::uint64_t ownerId = 0;

        // Per-callback failure tracking for error quarantine.
        std::unordered_map<std::string, std::size_t> callbackErrorCounts;
        std::unordered_set<std::string> quarantinedCallbacks;
    };

    // API documentation for LSP export
    struct LuaAPIDoc {
        std::string name;
        std::string description;
        std::vector<std::pair<std::string, std::string>> params; // name, type
        std::string returnType;
    };

    class LuaScriptManager {
    public:
        LuaScriptManager();
        ~LuaScriptManager();

        // Initialize Lua VM for a specific project
        bool init(const std::string& projectPath, flecs::world* world);

        // Shutdown and cleanup Lua VM
        void shutdown();

        // Bind ECS API to Lua
        void bindECS(flecs::world* world);

        // Load all scripts from project's scripts folder
        bool loadAllScripts();

        // Reload a specific script file
        bool reloadScript(const std::string& scriptPath);

        // Check for file changes and hot-reload
        void checkForChanges();

        // Run/stop the script lifecycle for Play mode. Script-created entities
        // carry an ECS ownership marker and are destroyed when the runtime stops.
        void startRuntime();
        void stopRuntime();

        // Scene requests are queued by Lua and consumed by EngineCore only at
        // a safe frame boundary, outside Flecs queries/deferred operations.
        bool hasPendingSceneLoad() const { return pendingScenePath_.has_value(); }
        std::optional<std::string> takePendingSceneLoad();
        void setCurrentScenePath(const std::string& path) { currentScenePath_ = path; }
        const std::string& getCurrentScenePath() const { return currentScenePath_; }

        // Export API definitions for LSP
        void exportAPIDefinitions();

        static constexpr std::size_t MaxConsecutiveCallbackErrors = 3;

        // Execute Lua function (e.g., onUpdate, onInit) with quarantine on repeated failures.
        template <typename... Args> void callFunction(const std::string& functionName, Args&&... args) {
            if (!initialized_) return;

            for (auto& scriptInfoPtr : scripts_) {
                ScriptInfo& scriptInfo = *scriptInfoPtr;
                if (!scriptInfo.loaded) continue;
                if (scriptInfo.quarantinedCallbacks.find(functionName) != scriptInfo.quarantinedCallbacks.end()) {
                    continue;
                }

                sol::protected_function func;
                if (functionName == "onUpdate")
                    func = scriptInfo.onUpdate;
                else if (functionName == "onInit")
                    func = scriptInfo.onInit;
                else if (functionName == "onShutdown")
                    func = scriptInfo.onShutdown;
                else
                    func = scriptInfo.env[functionName];

                if (func.valid()) {
                    auto result = func(std::forward<Args>(args)...);
                    if (!result.valid()) {
                        sol::error err = result;
                        const std::size_t count = ++scriptInfo.callbackErrorCounts[functionName];
                        std::cerr << "[Lua] Error calling " << functionName << " in " << scriptInfo.path << ": "
                                  << err.what() << std::endl;
                        lastError_ = err.what();
                        if (count >= MaxConsecutiveCallbackErrors) {
                            scriptInfo.quarantinedCallbacks.insert(functionName);
                            std::cerr << "[Lua] Quarantined repeatedly failing callback '" << functionName << "' in "
                                      << scriptInfo.path << " until reload." << std::endl;
                        }
                    } else {
                        scriptInfo.callbackErrorCounts[functionName] = 0;
                    }
                }
            }
        }

        // Execute registered Lua systems with per-system error quarantine.
        void executeSystems();

        // Get Lua state for advanced operations
        sol::state& getLuaState() { return lua_; }
        SystemManager& getSystemManager() { return systemManager_; }
        const SystemManager& getSystemManager() const { return systemManager_; }
        ScriptComponentRegistry* getScriptComponentRegistry() {
            return world_ ? &Levi::getScriptComponentRegistry(*world_) : nullptr;
        }
        const ScriptComponentRegistry* getScriptComponentRegistry() const {
            return world_ ? Levi::tryGetScriptComponentRegistry(*world_) : nullptr;
        }

        // Get script info
        const std::vector<std::unique_ptr<ScriptInfo>>& getScripts() const { return scripts_; }
        const std::string& getLastError() const { return lastError_; }
        bool isInitialized() const { return initialized_; }
        bool isRuntimeActive() const { return runtimeActive_; }

    private:
        bool loadScript(const std::string& scriptPath);
        void unloadScript(ScriptInfo& info);
        void scanScriptsFolder();
        std::vector<std::pair<std::string, std::filesystem::file_time_type>> discoverScriptFiles() const;
        void registerAPIDoc(const LuaAPIDoc& doc);

        sol::state lua_;
        SystemManager systemManager_;
        flecs::world* world_ = nullptr;
        std::string projectPath_;
        std::string scriptsFolder_;
        std::vector<std::unique_ptr<ScriptInfo>> scripts_;
        std::vector<LuaAPIDoc> apiDocs_; // Track all registered APIs
        std::string lastError_;
        bool initialized_ = false;
        bool runtimeActive_ = false;
        std::optional<std::string> pendingScenePath_;
        std::string currentScenePath_;
    };

} // namespace Levi
