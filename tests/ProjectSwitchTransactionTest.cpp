#include "Levi/Components.h"
#include "Levi/Engine.h"
#include "Levi/Physics2D.h"
#include "Levi/ScriptComponent.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

    void writeFile(const std::filesystem::path& path, const std::string& content) {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << content;
    }

} // namespace

int main() {
    const std::filesystem::path tempRoot = std::filesystem::temp_directory_path() / "levi_project_switch_test";
    std::error_code ec;
    std::filesystem::remove_all(tempRoot, ec);

    const std::filesystem::path projectA = tempRoot / "project_a";
    const std::filesystem::path projectB = tempRoot / "project_b";
    const std::filesystem::path brokenProject = tempRoot / "project_broken";

    writeFile(projectA / "scripts" / "a_components.lua", R"lua(
        ECS.defineComponent("CompA", { power = 10 })
    )lua");
    writeFile(projectA / "scripts" / "b_systems.lua", R"lua(
        ECS.registerSystem("SysA", {"CompA"}, function(e) end)
    )lua");

    writeFile(projectB / "scripts" / "a_components.lua", R"lua(
        ECS.defineComponent("CompB", { shield = 25 })
    )lua");
    writeFile(projectB / "scripts" / "b_systems.lua", R"lua(
        ECS.registerSystem("SysB", {"CompB"}, function(e) end)
    )lua");

    writeFile(brokenProject / "scripts" / "bad.lua", "function broken( !!! syntax error");

    Levi::EngineCore engine;
    std::string error;

    // 1. Open Project A cleanly.
    if (!engine.openProject(projectA, &error)) {
        std::cerr << "Failed to open Project A: " << error << '\n';
        return 1;
    }

    auto& world = engine.getWorld();
    auto entityA = world.entity("EntityFromA").set<Levi::Position2D>({10.0f, 20.0f});
    engine.setCurrentScenePath(projectA / "scenes" / "level_a.levscene.json");

    if (!engine.getScriptComponentRegistry().getSchema("CompA")) return 2;
    if (engine.getSystemManager().getSystems().size() != 1 || engine.getSystemManager().getSystems()[0].name != "SysA")
        return 3;

    // 2. Attempting to open a non-existent directory or a broken project must fail
    //    WITHOUT modifying Project A's live state.
    error.clear();
    if (engine.openProject(tempRoot / "does_not_exist", &error) || error.empty()) return 4;

    error.clear();
    if (engine.openProject(brokenProject, &error) || error.empty()) return 5;

    if (!entityA.is_alive()) return 6;
    if (!engine.getScriptComponentRegistry().getSchema("CompA")) return 7;
    if (engine.getSystemManager().getSystems().size() != 1 || engine.getSystemManager().getSystems()[0].name != "SysA")
        return 8;
    if (engine.getCurrentScenePath().empty()) return 9;

    // 3. Switch to Project B and verify complete unloading of Project A state.
    error.clear();
    if (!engine.openProject(projectB, &error)) {
        std::cerr << "Failed to switch to Project B: " << error << '\n';
        return 10;
    }

    if (world.lookup("EntityFromA")) return 11;
    if (engine.getScriptComponentRegistry().getSchema("CompA") != nullptr) return 12;
    if (Levi::findScriptSchemaEntity(world, "CompA")) return 13;
    if (!engine.getScriptComponentRegistry().getSchema("CompB")) return 14;
    if (engine.getSystemManager().getSystems().size() != 1 || engine.getSystemManager().getSystems()[0].name != "SysB")
        return 15;
    if (!engine.getCurrentScenePath().empty()) return 16;
    if (engine.getAssetManager().textureCount() != 0) return 17;
    if (engine.getAssetManager().getBasePath() != engine.getProjectPath().string()) return 18;

    // 4. Switch back to Project A to verify clean repeated transitions.
    if (!engine.openProject(projectA, &error)) return 19;
    if (!engine.getScriptComponentRegistry().getSchema("CompA") ||
        engine.getScriptComponentRegistry().getSchema("CompB") != nullptr)
        return 20;
    if (engine.getSystemManager().getSystems().size() != 1 || engine.getSystemManager().getSystems()[0].name != "SysA")
        return 21;

    engine.unloadProject();
    std::filesystem::remove_all(tempRoot, ec);
    return 0;
}
