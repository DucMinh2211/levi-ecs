#include "ImGuiTestHarness.h"

#include "ComponentEditorRegistry.h"
#include "Inspector.h"
#include "UndoRedoManager.h"

#include "Levi/Camera2D.h"
#include "Levi/Components.h"
#include "Levi/ScriptComponent.h"

#include <cmath>
#include <filesystem>
#include <string>
#include <variant>

namespace {

    bool near(float a, float b) {
        return std::fabs(a - b) < 0.001f;
    }

    struct CustomTagComponent {
        int level = 1;
    };

} // namespace

int main() {
    Levi::ScriptComponentRegistry::getInstance().clear();

    // --- 1. Path normalization & sibling-prefix protection ---
    const std::filesystem::path tempBase = std::filesystem::temp_directory_path() / "levi_inspector_test_root";
    const std::filesystem::path projectDir = tempBase / "proj";
    const std::filesystem::path siblingDir = tempBase / "proj2";
    std::filesystem::create_directories(projectDir / "assets" / "sprites");
    std::filesystem::create_directories(siblingDir / "assets");

    const std::string insideAbs = (projectDir / "assets" / "sprites" / "hero.png").string();
    const std::string siblingAbs = (siblingDir / "assets" / "intruder.png").string();

    if (Levi::normalizeProjectAssetPath(insideAbs, projectDir.string()) != "assets/sprites/hero.png") return 1;
    // A sibling folder sharing the string prefix "proj" ("proj2") must NOT be treated as inside "proj".
    if (Levi::normalizeProjectAssetPath(siblingAbs, projectDir.string()) != siblingAbs) return 2;
    if (Levi::normalizeProjectAssetPath("assets\\sprites\\..\\player.png", projectDir.string()) != "assets/player.png")
        return 3;

    // --- 2. Lua schema defaults & field-type initialization ---
    Levi::ScriptComponentSchema alphaSchema;
    alphaSchema.name = "AlphaScript";
    alphaSchema.fields = {
        {"speed", Levi::ScriptFieldType::Float, 2.5f},
        {"ammo", Levi::ScriptFieldType::Int, 30},
        {"title", Levi::ScriptFieldType::String, std::string("Scout")},
        {"enabled", Levi::ScriptFieldType::Bool, true},
        {"icon", Levi::ScriptFieldType::AssetPath, std::string("assets/default_icon.png")},
    };

    // BetaScript intentionally shares field names ("speed", "enabled") with AlphaScript
    // to verify ImGui ID scoping prevents cross-component collisions.
    Levi::ScriptComponentSchema betaSchema;
    betaSchema.name = "BetaScript";
    betaSchema.fields = {
        {"speed", Levi::ScriptFieldType::Float, 10.0f},
        {"enabled", Levi::ScriptFieldType::Bool, false},
    };

    auto& scriptRegistry = Levi::ScriptComponentRegistry::getInstance();
    scriptRegistry.registerSchema(alphaSchema);
    scriptRegistry.registerSchema(betaSchema);

    flecs::world world;
    Levi::UndoRedoManager history;
    Levi::Inspector inspector;

    // Register an extra custom component in ComponentEditorRegistry to verify extensibility.
    inspector.componentRegistry().registerComponent({
        "CustomTagComponent",
        "Custom Tag",
        {},
        [](flecs::entity e) { return e.has<CustomTagComponent>(); },
        [](flecs::entity e, Levi::UndoRedoManager& h) {
            h.execute(std::make_unique<Levi::LambdaCommand>(
                "Add Custom Tag",
                [e]() { Levi::applyImmediateEntityEdit(e, [](flecs::entity t) { t.remove<CustomTagComponent>(); }); },
                [e]() { Levi::applyImmediateEntityEdit(e, [](flecs::entity t) { t.set<CustomTagComponent>({7}); }); }));
        },
        [](flecs::entity e, Levi::UndoRedoManager& h) {
            const int prev = e.get<CustomTagComponent>()->level;
            h.execute(std::make_unique<Levi::LambdaCommand>(
                "Remove Custom Tag",
                [e, prev]() {
                    Levi::applyImmediateEntityEdit(e, [prev](flecs::entity t) { t.set<CustomTagComponent>({prev}); });
                },
                [e]() { Levi::applyImmediateEntityEdit(e, [](flecs::entity t) { t.remove<CustomTagComponent>(); }); }));
        },
        [](flecs::entity e, Levi::ComponentEditContext&) {
            ImGui::Text("Level %d", e.get<CustomTagComponent>()->level);
        },
    });

    auto alphaEntityTag = world.entity("AlphaScript").add<Levi::ScriptComponentSchemaTag>();
    auto betaEntityTag = world.entity("BetaScript").add<Levi::ScriptComponentSchemaTag>();

    auto entityA = world.entity("Hero");
    entityA.set<Levi::Position2D>({10.0f, 20.0f});
    entityA.set<Levi::Sprite2D>({"assets/initial.png", {64.0f, 64.0f}});
    // Attach AlphaScript with empty values map to prove Inspector initializes missing fields from declared
    // types/defaults rather than inserting float{0.0f}.
    entityA.set<Levi::ScriptComponent>(alphaEntityTag, Levi::ScriptComponent{"AlphaScript", {}});
    entityA.set<Levi::ScriptComponent>(betaEntityTag, Levi::makeDefaultScriptComponent(betaSchema));

    LeviTest::HeadlessImGuiHarness ui;
    flecs::entity selected = entityA;

    const auto renderInspector = [&]() {
        ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(520.0f, 840.0f), ImGuiCond_Always);
        inspector.render(selected, projectDir.string(), history);
    };

    ui.idleFrames(2, renderInspector);

    // Verify missing Lua fields were initialized to their declared variant types and schema defaults.
    const auto* alphaComp = entityA.get<Levi::ScriptComponent>(alphaEntityTag);
    if (!alphaComp) return 4;
    if (!std::holds_alternative<float>(alphaComp->values.at("speed")) ||
        !near(std::get<float>(alphaComp->values.at("speed")), 2.5f))
        return 5;
    if (!std::holds_alternative<int>(alphaComp->values.at("ammo")) || std::get<int>(alphaComp->values.at("ammo")) != 30)
        return 6;
    if (!std::holds_alternative<std::string>(alphaComp->values.at("title")) ||
        std::get<std::string>(alphaComp->values.at("title")) != "Scout")
        return 7;
    if (!std::holds_alternative<bool>(alphaComp->values.at("enabled")) ||
        !std::get<bool>(alphaComp->values.at("enabled")))
        return 8;
    if (!std::holds_alternative<std::string>(alphaComp->values.at("icon")) ||
        std::get<std::string>(alphaComp->values.at("icon")) != "assets/default_icon.png")
        return 9;

    ImGuiWindow* inspectorWin = ImGui::FindWindowByName("Inspector");
    if (!inspectorWin) return 10;

    // --- 3. Long entity name (>128 chars) + no-op edit suppression ---
    const ImGuiID nameId = LeviTest::HeadlessImGuiHarness::computeScopedId(inspectorWin, {"EntityHeader"}, "Name");
    auto nameRect = ui.locateItemRect(nameId, renderInspector);
    if (!nameRect) return 11;

    // Clicking and pressing Escape without changing text must NOT record a no-op undo command.
    ui.clickAt(nameRect->GetCenter(), ImGuiMouseButton_Left, renderInspector);
    ui.pressKey(ImGuiKey_Escape, renderInspector);
    if (history.canUndo()) return 12;

    const std::string longName(180, 'H');
    ui.replaceTextInInput(nameRect->GetCenter(), longName, true, renderInspector);
    if (std::string(entityA.name().c_str()) != longName) return 13;
    if (!history.canUndo() || std::string(history.undoName()) != "Rename Entity") return 14;
    if (!history.undo() || std::string(entityA.name().c_str()) != "Hero") return 15;
    if (!history.redo() || std::string(entityA.name().c_str()) != longName) return 16;
    history.clear();

    // --- 4. Native Position2D drag edit + stale edit cleanup on entity switch ---
    const ImGuiID posXId =
        LeviTest::HeadlessImGuiHarness::computeScopedId(inspectorWin, {"NativeComponents", "Position2D"}, "X");
    auto posXRect = ui.locateItemRect(posXId, renderInspector);
    if (!posXRect) return 17;

    ui.dragHorizontal(posXRect->GetCenter(), 30.0f, renderInspector);
    const float editedX = entityA.get<Levi::Position2D>()->x;
    if (near(editedX, 10.0f) || !history.canUndo()) return 18;
    if (!history.undo() || !near(entityA.get<Levi::Position2D>()->x, 10.0f)) return 19;
    if (!history.redo() || !near(entityA.get<Levi::Position2D>()->x, editedX)) return 20;
    history.clear();

    // Begin pressing on Position X, then switch selected entity mid-drag and verify pendingEditCount is cleaned.
    ImGui::GetIO().AddMousePosEvent(posXRect->GetCenter().x, posXRect->GetCenter().y);
    ui.stepFrame(renderInspector);
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    ui.stepFrame(renderInspector);
    if (inspector.pendingEditCount() == 0) return 21;

    auto entityB = world.entity("Sidekick");
    selected = entityB;
    ui.stepFrame(renderInspector);
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    ui.stepFrame(renderInspector);
    if (inspector.pendingEditCount() != 0 || history.canUndo()) return 22;

    selected = entityA;
    ui.idleFrames(2, renderInspector);

    // --- 5. Scoped Lua component IDs (AlphaScript vs BetaScript sharing field names) ---
    const ImGuiID alphaEnabledId = LeviTest::HeadlessImGuiHarness::computeScopedId(
        inspectorWin, {"LuaComponents", "AlphaScript", "enabled"}, "enabled");
    const ImGuiID betaEnabledId = LeviTest::HeadlessImGuiHarness::computeScopedId(
        inspectorWin, {"LuaComponents", "BetaScript", "enabled"}, "enabled");
    if (alphaEnabledId == betaEnabledId) return 23;

    auto betaEnabledRect = ui.locateItemRect(betaEnabledId, renderInspector);
    if (!betaEnabledRect) return 24;
    ui.clickAt(betaEnabledRect->GetCenter(), ImGuiMouseButton_Left, renderInspector);

    // Toggling BetaScript.enabled must NOT mutate AlphaScript.enabled!
    if (!std::get<bool>(entityA.get<Levi::ScriptComponent>(alphaEntityTag)->values.at("enabled"))) return 25;
    if (!std::get<bool>(entityA.get<Levi::ScriptComponent>(betaEntityTag)->values.at("enabled"))) return 26;
    if (!history.undo() || std::get<bool>(entityA.get<Levi::ScriptComponent>(betaEntityTag)->values.at("enabled")))
        return 27;
    history.clear();

    // --- 6. Asset path text edit (>512 chars / absolute project path) and drag-and-drop Undo/Redo ---
    const ImGuiID spriteTexId =
        LeviTest::HeadlessImGuiHarness::computeScopedId(inspectorWin, {"NativeComponents", "Sprite2D"}, "Texture");
    auto spriteTexRect = ui.locateItemRect(spriteTexId, renderInspector);
    if (!spriteTexRect) return 28;

    const std::string longRelativeSubpath = "assets/sprites/" + std::string(540, 'a') + ".png";
    const std::string longAbsoluteInsideProject = (projectDir / longRelativeSubpath).string();
    ui.replaceTextInInput(spriteTexRect->GetCenter(), longAbsoluteInsideProject, true, renderInspector);

    if (entityA.get<Levi::Sprite2D>()->texturePath != longRelativeSubpath) return 29;
    if (!history.canUndo() || std::string(history.undoName()) != "Edit Sprite Texture") return 30;
    if (!history.undo() || entityA.get<Levi::Sprite2D>()->texturePath != "assets/initial.png") return 31;
    if (!history.redo() || entityA.get<Levi::Sprite2D>()->texturePath != longRelativeSubpath) return 32;

    // Drop a LEVI_ASSET_PATH payload onto Sprite2D Texture and verify undo/redo.
    spriteTexRect = ui.locateItemRect(spriteTexId, renderInspector);
    if (!spriteTexRect) return 33;
    ui.dropExternalAssetPayload(spriteTexRect->GetCenter(), "assets/sprites/dropped_hero.png", renderInspector);
    if (entityA.get<Levi::Sprite2D>()->texturePath != "assets/sprites/dropped_hero.png") return 34;
    if (!history.undo() || entityA.get<Levi::Sprite2D>()->texturePath != longRelativeSubpath) return 35;
    if (!history.redo() || entityA.get<Levi::Sprite2D>()->texturePath != "assets/sprites/dropped_hero.png") return 36;

    // Also drop onto Lua AssetPath field (AlphaScript.icon) and verify undo/redo.
    const ImGuiID luaIconId =
        LeviTest::HeadlessImGuiHarness::computeScopedId(inspectorWin, {"LuaComponents", "AlphaScript", "icon"}, "icon");
    auto luaIconRect = ui.locateItemRect(luaIconId, renderInspector);
    if (!luaIconRect) return 37;
    ui.dropExternalAssetPayload(luaIconRect->GetCenter(), insideAbs, renderInspector);
    if (std::get<std::string>(entityA.get<Levi::ScriptComponent>(alphaEntityTag)->values.at("icon")) !=
        "assets/sprites/hero.png")
        return 38;
    if (!history.undo() ||
        std::get<std::string>(entityA.get<Levi::ScriptComponent>(alphaEntityTag)->values.at("icon")) !=
            "assets/default_icon.png")
        return 39;
    history.clear();

    // --- 7. Exclusive Active Camera activation & complete multi-camera undo/redo ---
    auto camEntity1 = world.entity("CamOne").set<Levi::Position2D>({0.0f, 0.0f}).set<Levi::Camera2D>({});
    Levi::Camera2D inactiveCam;
    inactiveCam.active = false;
    auto camEntity2 = world.entity("CamTwo").set<Levi::Position2D>({100.0f, 0.0f}).set<Levi::Camera2D>(inactiveCam);

    if (Levi::Camera2DSystem::findActive(world) != camEntity1) return 40;

    selected = camEntity2;
    ui.idleFrames(2, renderInspector);

    const ImGuiID activeCamCheckboxId = LeviTest::HeadlessImGuiHarness::computeScopedId(
        inspectorWin, {"NativeComponents", "Camera2D"}, "Active Camera");
    auto activeCamRect = ui.locateItemRect(activeCamCheckboxId, renderInspector);
    if (!activeCamRect) return 41;

    ui.clickAt(activeCamRect->GetCenter(), ImGuiMouseButton_Left, renderInspector);
    if (!camEntity2.get<Levi::Camera2D>()->active || camEntity1.get<Levi::Camera2D>()->active) return 42;
    if (Levi::Camera2DSystem::findActive(world) != camEntity2) return 43;

    // Undo restores CamOne=active and CamTwo=inactive simultaneously.
    if (!history.undo()) return 44;
    if (!camEntity1.get<Levi::Camera2D>()->active || camEntity2.get<Levi::Camera2D>()->active) return 45;
    if (Levi::Camera2DSystem::findActive(world) != camEntity1) return 46;

    // Redo re-applies exclusive CamTwo activation.
    if (!history.redo()) return 47;
    if (!camEntity2.get<Levi::Camera2D>()->active || camEntity1.get<Levi::Camera2D>()->active) return 48;
    history.clear();

    // --- 8. ComponentEditorRegistry dependencies (RigidBody2D adds/removes Position2D) & custom components ---
    auto bareEntity = world.entity("Bare");
    const auto* rigidBodyEntry = inspector.componentRegistry().find("RigidBody2D");
    const auto* customEntry = inspector.componentRegistry().find("CustomTagComponent");
    if (!rigidBodyEntry || !customEntry) return 49;

    rigidBodyEntry->add(bareEntity, history);
    if (!bareEntity.has<Levi::RigidBody2D>() || !bareEntity.has<Levi::Position2D>()) return 50;
    if (!history.undo() || bareEntity.has<Levi::RigidBody2D>() || bareEntity.has<Levi::Position2D>()) return 51;
    if (!history.redo() || !bareEntity.has<Levi::RigidBody2D>() || !bareEntity.has<Levi::Position2D>()) return 52;

    customEntry->add(bareEntity, history);
    if (!bareEntity.has<CustomTagComponent>() || bareEntity.get<CustomTagComponent>()->level != 7) return 53;
    customEntry->remove(bareEntity, history);
    if (bareEntity.has<CustomTagComponent>()) return 54;
    if (!history.undo() || !bareEntity.has<CustomTagComponent>() || bareEntity.get<CustomTagComponent>()->level != 7)
        return 55;

    std::error_code cleanupEc;
    std::filesystem::remove_all(tempBase, cleanupEc);
    scriptRegistry.clear();
    return 0;
}
