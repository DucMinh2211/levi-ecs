#include "Levi/Components.h"
#include "Levi/LuaScriptManager.h"
#include "Levi/ScriptComponent.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

    void writeFile(const std::filesystem::path& path, const std::string& content, bool bumpMtime = false) {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << content;
        out.close();
        if (bumpMtime) {
            const auto now = std::filesystem::last_write_time(path);
            std::filesystem::last_write_time(path, now + std::chrono::seconds(2));
        }
    }

} // namespace

int main() {
    const std::filesystem::path tempRoot = std::filesystem::temp_directory_path() / "levi_hot_reload_test";
    std::error_code ec;
    std::filesystem::remove_all(tempRoot, ec);

    const std::filesystem::path scriptsDir = tempRoot / "scripts";
    const std::filesystem::path schemaFile = scriptsDir / "a_schema.lua";
    const std::filesystem::path workerFile = scriptsDir / "b_worker.lua";
    const std::filesystem::path rivalFile = scriptsDir / "c_rival.lua";

    writeFile(schemaFile, R"lua(
        ECS.defineComponent("Stats", {
            hp = 100,
            speed = 2.0,
            obsolete = true
        })
    )lua");

    writeFile(workerFile, R"lua(
        local owned = nil
        function onInit()
            owned = ECS.createEntity("WorkerEntityV1")
            ECS.addPosition(owned, 1, 2)
        end
        function onUpdate(dt)
            if owned then
                local p = ECS.getPosition(owned)
                if p then ECS.setPosition(owned, p.x + 1, p.y) end
            end
        end
        ECS.registerSystem("WorkerSysV1", {"Position2D"}, function(e) end)
    )lua");

    writeFile(rivalFile, R"lua(
        duplicateRejected = false
        local ok, err = ECS.registerSystem("WorkerSysV1", {"Position2D"}, function(e) end)
        duplicateRejected = (ok == false and type(err) == "string")
    )lua");

    flecs::world world;
    auto hero = world.entity("Hero");

    Levi::LuaScriptManager lua;
    if (!lua.init(tempRoot.string(), &world)) {
        std::cerr << "Initial LuaScriptManager::init failed: " << lua.getLastError() << '\n';
        return 1;
    }

    // Verify duplicate system name across scripts was rejected.
    const Levi::ScriptInfo* rivalInfo = nullptr;
    for (const auto& s : lua.getScripts()) {
        if (s->path == rivalFile.lexically_normal().string()) rivalInfo = s.get();
    }
    if (!rivalInfo || !rivalInfo->env.get<bool>("duplicateRejected")) return 2;
    if (lua.getSystemManager().getSystems().size() != 1 || lua.getSystemManager().getSystems()[0].name != "WorkerSysV1")
        return 3;

    // Attach Stats to Hero and customize hp before schema evolution.
    auto statsSchemaEntity = Levi::findScriptSchemaEntity(world, "Stats");
    if (!statsSchemaEntity) return 4;
    auto statsComp = Levi::makeDefaultScriptComponent(*Levi::getScriptComponentRegistry(world).getSchema("Stats"));
    statsComp.values["hp"] = 77;
    hero.set<Levi::ScriptComponent>(statsSchemaEntity, statsComp);

    lua.startRuntime();
    auto workerEntity = world.lookup("WorkerEntityV1");
    if (!workerEntity || !workerEntity.is_alive()) return 5;

    // --- 1. Failed reload (syntax error + mid-load runtime error) must keep last good script active ---
    writeFile(workerFile, "function broken( !!! syntax error", true);
    if (lua.reloadScript(workerFile.lexically_normal().string())) return 6;
    if (!world.lookup("WorkerEntityV1")) return 7;
    if (lua.getSystemManager().getSystems().size() != 1 || lua.getSystemManager().getSystems()[0].name != "WorkerSysV1")
        return 8;

    lua.callFunction("onUpdate", 0.016f);
    if (workerEntity.get<Levi::Position2D>()->x != 2.0f) return 9; // Last good onUpdate still runs!

    // Runtime error after creating a staging entity must roll back the staging entity.
    writeFile(workerFile, R"lua(
        ECS.createEntity("LeakedStagingEntity")
        error("boom during top-level load")
    )lua",
              true);
    if (lua.reloadScript(workerFile.lexically_normal().string())) return 10;
    if (world.lookup("LeakedStagingEntity")) return 11;
    if (!world.lookup("WorkerEntityV1")) return 12;

    // --- 2. Successful reload renames system & replaces owned entity cleanly ---
    writeFile(workerFile, R"lua(
        function onInit()
            local e = ECS.createEntity("WorkerEntityV2")
            ECS.addPosition(e, 10, 20)
        end
        ECS.registerSystem("WorkerSysV2", {"Position2D"}, function(e) end)
    )lua",
              true);
    if (!lua.reloadScript(workerFile.lexically_normal().string())) return 13;
    if (world.lookup("WorkerEntityV1")) return 14;
    if (!world.lookup("WorkerEntityV2")) return 15;
    if (lua.getSystemManager().getSystems().size() != 1 || lua.getSystemManager().getSystems()[0].name != "WorkerSysV2")
        return 16;

    // --- 3. Schema evolution & default-value migration on reload ---
    writeFile(schemaFile, R"lua(
        ECS.defineComponent("Stats", {
            hp = 200,
            speed = "fast",
            armor = 15
        })
    )lua",
              true);
    if (!lua.reloadScript(schemaFile.lexically_normal().string())) return 17;

    const auto* migrated = hero.get<Levi::ScriptComponent>(statsSchemaEntity);
    if (!migrated) return 18;
    // Existing hp=77 preserved (type still Int), speed migrated Float->String("fast"), armor added=15, obsolete
    // dropped.
    if (!std::holds_alternative<int>(migrated->values.at("hp")) || std::get<int>(migrated->values.at("hp")) != 77)
        return 19;
    if (!std::holds_alternative<std::string>(migrated->values.at("speed")) ||
        std::get<std::string>(migrated->values.at("speed")) != "fast")
        return 20;
    if (!std::holds_alternative<int>(migrated->values.at("armor")) || std::get<int>(migrated->values.at("armor")) != 15)
        return 21;
    if (migrated->values.find("obsolete") != migrated->values.end()) return 22;

    // --- 4. Added, renamed, and deleted script files via checkForChanges() ---
    const std::filesystem::path dynamicFile = scriptsDir / "d_dynamic.lua";
    const std::filesystem::path renamedFile = scriptsDir / "e_dynamic_renamed.lua";

    writeFile(dynamicFile, R"lua(
        function onInit()
            ECS.createEntity("DynamicEntity")
        end
        function onShutdown()
            local h = ECS.findEntity("Hero")
            if h then ECS.setPosition(h, 99, 88) end
        end
        ECS.registerSystem("DynamicSys", {"Position2D"}, function(e) end)
    )lua");
    lua.checkForChanges();
    if (!world.lookup("DynamicEntity")) return 23;
    if (lua.getSystemManager().getSystems().size() != 2) return 24;

    // Rename file: old script shuts down & unloads, new script loads.
    std::filesystem::rename(dynamicFile, renamedFile);
    lua.checkForChanges();
    if (!hero.has<Levi::Position2D>() || hero.get<Levi::Position2D>()->x != 99.0f) return 25;
    if (!world.lookup("DynamicEntity")) return 26; // Recreated by renamed file's onInit.

    // Delete file: script shuts down, owned entity & system are removed.
    std::filesystem::remove(renamedFile);
    lua.checkForChanges();
    if (world.lookup("DynamicEntity")) return 27;
    if (lua.getSystemManager().getSystems().size() != 1) return 28;

    // --- 5. Callback quarantine after repeated errors, cleared upon reload ---
    const std::filesystem::path flakyFile = scriptsDir / "f_flaky.lua";
    writeFile(flakyFile, R"lua(
        ticks = 0
        function onUpdate(dt)
            ticks = ticks + 1
            error("simulated frame failure")
        end
    )lua");
    lua.checkForChanges();

    for (int i = 0; i < 8; ++i) {
        lua.callFunction("onUpdate", 0.016f);
    }

    const Levi::ScriptInfo* flakyInfo = nullptr;
    for (const auto& s : lua.getScripts()) {
        if (s->path == flakyFile.lexically_normal().string()) flakyInfo = s.get();
    }
    if (!flakyInfo) return 29;
    // Must stop invoking after MaxConsecutiveCallbackErrors (3) instead of running all 8 frames.
    if (flakyInfo->env.get<int>("ticks") != static_cast<int>(Levi::LuaScriptManager::MaxConsecutiveCallbackErrors))
        return 30;
    if (flakyInfo->quarantinedCallbacks.find("onUpdate") == flakyInfo->quarantinedCallbacks.end()) return 31;

    // Fixing and reloading the script clears quarantine and resumes execution.
    writeFile(flakyFile, R"lua(
        ticks = 0
        function onUpdate(dt)
            ticks = ticks + 1
        end
    )lua",
              true);
    lua.checkForChanges();
    lua.callFunction("onUpdate", 0.016f);
    lua.callFunction("onUpdate", 0.016f);
    if (flakyInfo->env.get<int>("ticks") != 2) return 32;
    if (!flakyInfo->quarantinedCallbacks.empty()) return 33;

    lua.shutdown();
    std::filesystem::remove_all(tempRoot, ec);
    return 0;
}
