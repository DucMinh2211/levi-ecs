#include "Levi/Components.h"
#include "Levi/LuaScriptManager.h"
#include "Levi/ScriptComponent.h"

#include <cmath>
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

    bool near(float a, float b) {
        return std::fabs(a - b) < 0.001f;
    }

} // namespace

int main() {
    const std::filesystem::path tempRoot = std::filesystem::temp_directory_path() / "levi_lua_boundary_test";
    std::error_code ec;
    std::filesystem::remove_all(tempRoot, ec);

    const std::filesystem::path proj1 = tempRoot / "project_one";
    const std::filesystem::path proj2 = tempRoot / "project_two";
    std::filesystem::create_directories(proj1 / "assets");
    std::filesystem::create_directories(proj2 / "assets");

    writeFile(proj1 / "scripts" / "a_components.lua", R"lua(
        ECS.defineComponent("Inventory", {
            slots = 12,
            weight = 3.5,
            label = "Backpack",
            equipped = true,
            icon = ECS.AssetPath("assets\\bag.png")
        })
    )lua");

    writeFile(proj1 / "scripts" / "b_systems.lua", R"lua(
        ECS.registerSystem("InventorySystem", {"Position2D", "Inventory"}, function(e) end)
    )lua");

    writeFile(proj2 / "scripts" / "a_components.lua", R"lua(
        ECS.defineComponent("Mana", {
            current = 50
        })
    )lua");

    writeFile(proj2 / "scripts" / "b_systems.lua", R"lua(
        ECS.registerSystem("ManaSystem", {"Mana"}, function(e) end)
    )lua");

    // --- 1. Multi-world registry isolation (no process-global singletons) ---
    flecs::world world1;
    flecs::world world2;
    auto preExistingSceneEntity = world1.entity("SceneHero");

    Levi::LuaScriptManager lua1;
    Levi::LuaScriptManager lua2;
    if (!lua1.init(proj1.string(), &world1)) return 1;
    if (!lua2.init(proj2.string(), &world2)) return 2;

    if (!Levi::getScriptComponentRegistry(world1).getSchema("Inventory") ||
        Levi::getScriptComponentRegistry(world1).getSchema("Mana") != nullptr)
        return 3;
    if (!Levi::getScriptComponentRegistry(world2).getSchema("Mana") ||
        Levi::getScriptComponentRegistry(world2).getSchema("Inventory") != nullptr)
        return 4;

    if (lua1.getSystemManager().getSystems().size() != 1 ||
        lua1.getSystemManager().getSystems()[0].name != "InventorySystem")
        return 5;
    if (lua2.getSystemManager().getSystems().size() != 1 ||
        lua2.getSystemManager().getSystems()[0].name != "ManaSystem")
        return 6;

    // Schema entities must be namespaced under LeviScriptSchemas, never in root scope.
    if (world1.lookup("Inventory")) return 7;
    auto invSchemaCheck = Levi::findScriptSchemaEntity(world1, "Inventory");
    if (!invSchemaCheck || !invSchemaCheck.is_alive()) return 8;

    // Shutting down lua2 must not affect world1/lua1.
    lua2.shutdown();
    if (!Levi::getScriptComponentRegistry(world1).getSchema("Inventory") ||
        lua1.getSystemManager().getSystems().size() != 1)
        return 9;

    // --- 2. Validate entity liveness/generation, schema collisions, types, asset paths, and query names ---
    auto tempEntity = world1.entity("TempVictim");
    const std::uint64_t deadId = tempEntity.id();
    tempEntity.destruct();

    auto liveEntity = world1.entity("LiveActor");
    const std::uint64_t liveId = liveEntity.id();
    const std::string absAssetInsideProj1 = (proj1 / "assets" / "hero.png").generic_string();

    auto& L = lua1.getLuaState();
    L["DEAD_ID"] = deadId;
    L["LIVE_ID"] = liveId;
    L["ABS_ASSET"] = absAssetInsideProj1;

    auto res = L.safe_script(R"lua(
        -- Dead entity mutations must fail with structured (false, err)
        local ok, err = ECS.setPosition(DEAD_ID, 1, 2)
        assert(ok == false and type(err) == "string" and #err > 0, "setPosition accepted dead entity")

        ok, err = ECS.addSprite(DEAD_ID, "assets/hero.png", 32, 32)
        assert(ok == false and type(err) == "string", "addSprite accepted dead entity")

        ok, err = ECS.addComponent(DEAD_ID, "Inventory")
        assert(ok == false and type(err) == "string", "addComponent accepted dead entity")

        -- Schema collisions with native components or existing scene entities must be rejected
        ok, err = ECS.defineComponent("Position2D", { x = 1 })
        assert(ok == false and type(err) == "string", "Position2D collision allowed")

        ok, err = ECS.defineComponent("SceneHero", { hp = 1 })
        assert(ok == false and type(err) == "string", "SceneHero collision allowed")

        -- System query typos must fail and not create ghost entities
        ok, err = ECS.registerSystem("TypoSys", {"Postion2D"}, function(e) end)
        assert(ok == false and type(err) == "string", "Typo system query allowed")

        -- Sprite paths inside project must be normalized to project-relative generic paths
        ok, err = ECS.addSprite(LIVE_ID, ABS_ASSET, 48, 64)
        assert(ok == true and err == nil, "addSprite failed on live entity")
        local spr = ECS.getSprite(LIVE_ID)
        assert(spr ~= nil and spr.texturePath == "assets/hero.png", "sprite path was not normalized")

        -- Add Inventory and verify defaults + strict field/type validation
        ok, err = ECS.addComponent(LIVE_ID, "Inventory")
        assert(ok == true, "addComponent failed")
        assert(ECS.getComponentValue(LIVE_ID, "Inventory", "slots") == 12, "default int mismatch")
        assert(ECS.getComponentValue(LIVE_ID, "Inventory", "icon") == "assets/bag.png", "default asset path mismatch")

        -- Undeclared field and type mismatches must fail without mutating values
        ok, err = ECS.setComponentValue(LIVE_ID, "Inventory", "unknownField", 5)
        assert(ok == false and type(err) == "string", "undeclared field allowed")

        ok, err = ECS.setComponentValue(LIVE_ID, "Inventory", "slots", 3.5)
        assert(ok == false and type(err) == "string", "fractional float allowed for int field")

        ok, err = ECS.setComponentValue(LIVE_ID, "Inventory", "slots", "ten")
        assert(ok == false and type(err) == "string", "string allowed for int field")

        ok, err = ECS.setComponentValue(LIVE_ID, "Inventory", "equipped", 1)
        assert(ok == false and type(err) == "string", "number allowed for bool field")

        -- Valid typed mutations succeed and normalize AssetPath
        ok, err = ECS.setComponentValue(LIVE_ID, "Inventory", "slots", 24)
        assert(ok == true, "valid int update failed")
        ok, err = ECS.setComponentValue(LIVE_ID, "Inventory", "icon", ABS_ASSET)
        assert(ok == true, "valid asset path update failed")
    )lua");

    if (!res.valid()) {
        sol::error err = res;
        std::cerr << "Lua boundary assertions failed: " << err.what() << '\n';
        lua1.shutdown();
        std::filesystem::remove_all(tempRoot, ec);
        return 10;
    }

    // Typo system must NOT have created a stray "Postion2D" entity or registered the system.
    if (world1.lookup("Postion2D") || Levi::findScriptSchemaEntity(world1, "Postion2D")) return 11;
    if (lua1.getSystemManager().getSystems().size() != 1) return 12;

    // Verify stored C++ component values & types.
    const auto* sprite = liveEntity.get<Levi::Sprite2D>();
    if (!sprite || sprite->texturePath != "assets/hero.png") return 13;

    const auto invSchemaEntity = Levi::findScriptSchemaEntity(world1, "Inventory");
    const auto* inv = liveEntity.get<Levi::ScriptComponent>(invSchemaEntity);
    if (!inv) return 14;
    if (!std::holds_alternative<int>(inv->values.at("slots")) || std::get<int>(inv->values.at("slots")) != 24)
        return 15;
    if (!std::holds_alternative<float>(inv->values.at("weight")) ||
        !near(std::get<float>(inv->values.at("weight")), 3.5f))
        return 16;
    if (!std::holds_alternative<std::string>(inv->values.at("icon")) ||
        std::get<std::string>(inv->values.at("icon")) != "assets/hero.png")
        return 17;

    if (!preExistingSceneEntity.is_alive()) return 18;

    lua1.shutdown();
    std::filesystem::remove_all(tempRoot, ec);
    return 0;
}
