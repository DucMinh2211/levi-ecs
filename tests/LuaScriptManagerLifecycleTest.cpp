#include "Levi/LuaScriptManager.h"
#include "Levi/ScriptComponent.h"
#include "Levi/SystemManager.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

int main() {
    // The world must outlive the Lua manager. This mirrors EngineCore's member
    // order and guards the shutdown sequence that previously asserted in Flecs.
    flecs::world world;

    {
        Levi::LuaScriptManager scripts;

        for (int cycle = 0; cycle < 2; ++cycle) {
            if (!scripts.init(LEVI_TEST_PROJECT_DIR, &world)) {
                std::cerr << "Failed to initialize scripts in cycle " << cycle << '\n';
                return 1;
            }

            const auto* healthSchema = Levi::ScriptComponentRegistry::getInstance().getSchema("Health");
            const auto* spinSchema = Levi::ScriptComponentRegistry::getInstance().getSchema("SpinData");
            if (!healthSchema || !spinSchema) {
                std::cerr << "Expected Lua component schemas were not registered\n";
                return 22;
            }
            for (const auto& field : healthSchema->fields) {
                if ((field.name == "hp" || field.name == "maxHp") &&
                    (field.type != Levi::ScriptFieldType::Int || !field.defaultValue ||
                     !std::holds_alternative<int>(*field.defaultValue) || std::get<int>(*field.defaultValue) != 100)) {
                    std::cerr << "Health integer schema default was not preserved\n";
                    return 23;
                }
            }

            sol::table input = scripts.getLuaState()["Input"];
            sol::table physics = scripts.getLuaState()["Physics"];
            sol::table camera = scripts.getLuaState()["Camera"];
            sol::table scene = scripts.getLuaState()["Scene"];
            if (!input.valid() || !input["isKeyDown"].valid() || !physics.valid() || !physics["overlaps"].valid() ||
                !physics["applyImpulse"].valid() || !physics["beganContact"].valid() || !camera.valid() ||
                !camera["move"].valid() || !camera["shake"].valid() || !scene.valid() || !scene["load"].valid() ||
                !scene["reload"].valid()) {
                std::cerr << "Input/Physics/Camera/Scene Lua API was not registered\n";
                return 5;
            }

            const std::filesystem::path projectRoot(LEVI_TEST_PROJECT_DIR);
            const auto projectConfig = projectRoot / ".luarc.json";
            const auto scriptsConfig = projectRoot / "scripts" / ".luarc.json";
            const auto apiDefinitions = projectRoot / "scripts" / "levi-api" / "ecs.lua";
            if (!std::filesystem::exists(projectConfig) || !std::filesystem::exists(scriptsConfig) ||
                !std::filesystem::exists(apiDefinitions)) {
                std::cerr << "LuaLS workspace files were not generated\n";
                return 6;
            }

            std::ifstream apiFile(apiDefinitions, std::ios::binary);
            const std::string apiText{std::istreambuf_iterator<char>(apiFile), std::istreambuf_iterator<char>()};
            if (apiText.find("function ECS.createEntity") == std::string::npos ||
                apiText.find("function ECS.findEntity") == std::string::npos ||
                apiText.find("function Input.isKeyDown") == std::string::npos ||
                apiText.find("function Physics.overlaps") == std::string::npos ||
                apiText.find("function Physics.applyImpulse") == std::string::npos ||
                apiText.find("function ECS.addRigidBody") == std::string::npos ||
                apiText.find("function Camera.shake") == std::string::npos ||
                apiText.find("function Scene.load") == std::string::npos) {
                std::cerr << "Generated LuaLS definitions are incomplete\n";
                return 7;
            }

            if (scripts.getScripts().empty()) {
                std::cerr << "No Lua script was loaded for runtime lifecycle test\n";
                return 8;
            }
            if (scripts.getScripts().size() < 2) {
                std::cerr << "Ownership test requires at least two isolated scripts\n";
                return 14;
            }

            const std::string suffix = std::to_string(cycle);
            const std::string sceneName = "__LeviSceneEntity" + suffix;
            const std::string firstOwnedName = "__LeviOwnedByFirst" + suffix;
            const std::string secondOwnedName = "__LeviOwnedBySecond" + suffix;
            const std::string disposableName = "__LeviDisposable" + suffix;
            const std::string globalOwnedName = "__LeviGlobalOwned" + suffix;
            const auto sceneEntity = world.entity(sceneName.c_str());

            auto& runtimeScript = *scripts.getScripts()[0];
            auto defineRuntimeInit =
                scripts.getLuaState().safe_script("function onInit() "
                                                  "duplicateSceneRejected = ECS.createEntity('" +
                                                      sceneName +
                                                      "') == nil; "
                                                      "sceneLookupWorks = ECS.findEntity('" +
                                                      sceneName +
                                                      "') ~= nil; "
                                                      "sceneDeleteRejected = ECS.deleteEntity(ECS.findEntity('" +
                                                      sceneName +
                                                      "')) == false; "
                                                      "firstOwned = ECS.createEntity('" +
                                                      firstOwnedName +
                                                      "'); "
                                                      "ownDeleteWorks = ECS.deleteEntity(ECS.createEntity('" +
                                                      disposableName + "')) == true; end",
                                                  runtimeScript.env);
            if (!defineRuntimeInit.valid()) {
                std::cerr << "Could not define runtime lifecycle fixture\n";
                return 9;
            }
            runtimeScript.onInit = runtimeScript.env["onInit"];

            auto& secondScript = *scripts.getScripts()[1];
            auto defineSecondRuntimeInit = scripts.getLuaState().safe_script(
                "function onInit() "
                "foreignEntity = ECS.findEntity('" +
                    firstOwnedName +
                    "'); "
                    "duplicateOwnedRejected = ECS.createEntity('" +
                    firstOwnedName +
                    "') == nil; "
                    "foreignDeleteRejected = ECS.deleteEntity(foreignEntity) == false; "
                    "globalDeleteRejected = _G.ECS.deleteEntity(foreignEntity) == false; "
                    "globalOwned = _G.ECS.createEntity('" +
                    globalOwnedName +
                    "'); "
                    "secondOwned = ECS.createEntity('" +
                    secondOwnedName + "'); end",
                secondScript.env);
            if (!defineSecondRuntimeInit.valid()) {
                std::cerr << "Could not define cross-script ownership fixture\n";
                return 15;
            }
            secondScript.onInit = secondScript.env["onInit"];

            scripts.startRuntime();
            const auto firstOwnedEntity = world.lookup(firstOwnedName.c_str());
            const auto secondOwnedEntity = world.lookup(secondOwnedName.c_str());
            const auto globalOwnedEntity = world.lookup(globalOwnedName.c_str());
            if (!scripts.isRuntimeActive() || !firstOwnedEntity || !firstOwnedEntity.is_alive() || !secondOwnedEntity ||
                !secondOwnedEntity.is_alive() || !globalOwnedEntity || !globalOwnedEntity.is_alive()) {
                std::cerr << "onInit did not create the owned runtime entities\n";
                return 10;
            }
            if (!runtimeScript.env.get<bool>("duplicateSceneRejected") ||
                !runtimeScript.env.get<bool>("sceneLookupWorks") ||
                !runtimeScript.env.get<bool>("sceneDeleteRejected") || !runtimeScript.env.get<bool>("ownDeleteWorks") ||
                !secondScript.env.get<bool>("duplicateOwnedRejected") ||
                !secondScript.env.get<bool>("foreignDeleteRejected") ||
                !secondScript.env.get<bool>("globalDeleteRejected")) {
                std::cerr << "Duplicate-name or cross-script ownership rules were violated\n";
                return 16;
            }
            if (!sceneEntity.is_alive() || !firstOwnedEntity.is_alive()) {
                std::cerr << "A script deleted an entity it did not own\n";
                return 17;
            }

            scripts.setCurrentScenePath("scenes/level_1.levscene.json");
            sol::protected_function queueScene = scene["load"];
            auto queued = queueScene("scenes/level_2.levscene.json");
            if (!queued.valid() || !queued.get<bool>() || !scripts.hasPendingSceneLoad()) {
                std::cerr << "Scene.load did not queue a runtime request\n";
                return 12;
            }
            const auto requestedScene = scripts.takePendingSceneLoad();
            if (!requestedScene || *requestedScene != "scenes/level_2.levscene.json" || scripts.hasPendingSceneLoad()) {
                std::cerr << "Queued runtime scene request was not consumed correctly\n";
                return 13;
            }

            if (!scripts.reloadScript(runtimeScript.path)) {
                std::cerr << "Could not reload the first ownership fixture\n";
                return 19;
            }
            if (!sceneEntity.is_alive() || !secondOwnedEntity.is_alive() || !globalOwnedEntity.is_alive()) {
                std::cerr << "Hot reload deleted a scene entity or another script's entity\n";
                return 20;
            }
            const auto reloadedFirstEntity = world.lookup(firstOwnedName.c_str());
            if (reloadedFirstEntity && reloadedFirstEntity.is_alive()) {
                std::cerr << "Hot reload retained an entity owned by the reloaded script\n";
                return 21;
            }

            scripts.stopRuntime();
            const auto stoppedFirstEntity = world.lookup(firstOwnedName.c_str());
            const auto stoppedSecondEntity = world.lookup(secondOwnedName.c_str());
            const auto stoppedGlobalEntity = world.lookup(globalOwnedName.c_str());
            if (scripts.isRuntimeActive() || (stoppedFirstEntity && stoppedFirstEntity.is_alive()) ||
                (stoppedSecondEntity && stoppedSecondEntity.is_alive()) ||
                (stoppedGlobalEntity && stoppedGlobalEntity.is_alive())) {
                std::cerr << "Owned runtime entity survived stopRuntime\n";
                return 11;
            }
            if (!sceneEntity.is_alive()) {
                std::cerr << "Pre-existing scene entity was deleted during stopRuntime\n";
                return 18;
            }
            sceneEntity.destruct();

            scripts.callFunction("onUpdate", 0.016f);
            scripts.shutdown();

            if (scripts.isInitialized()) {
                std::cerr << "Lua manager remained initialized after shutdown\n";
                return 2;
            }
            if (!Levi::SystemManager::getInstance().getSystems().empty()) {
                std::cerr << "Lua callbacks survived VM shutdown\n";
                return 3;
            }
            if (!Levi::ScriptComponentRegistry::getInstance().getSchemas().empty()) {
                std::cerr << "Script schemas survived project shutdown\n";
                return 4;
            }
        }
    }

    return 0;
}
