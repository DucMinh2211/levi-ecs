#include "ComponentEditorRegistry.h"
#include "CreateEntityCommand.h"
#include "UndoRedoManager.h"

#include "Levi/Components.h"
#include "Levi/ScriptComponent.h"

#include <memory>
#include <string>

int main() {
    flecs::world world;
    Levi::UndoRedoManager history;

    auto healthSchema = world.entity("Health");

    // 1. Create two roots without renaming the first to verify unique default names and identity tracking.
    auto createRootCmd = std::make_unique<Levi::CreateEntityCommand>(world);
    auto* createRootPtr = createRootCmd.get();
    history.execute(std::move(createRootCmd));

    flecs::entity root = createRootPtr->createdEntity();
    const flecs::entity_t rootId = root.id();
    if (!root || !root.is_alive()) return 1;
    if (std::string(root.name().c_str()) != "New Entity") return 2;

    auto createSecondRootCmd = std::make_unique<Levi::CreateEntityCommand>(world);
    auto* createSecondRootPtr = createSecondRootCmd.get();
    history.execute(std::move(createSecondRootCmd));

    flecs::entity secondRoot = createSecondRootPtr->createdEntity();
    const flecs::entity_t secondRootId = secondRoot.id();
    if (!secondRoot || !secondRoot.is_alive() || secondRootId == rootId) return 3;
    if (std::string(secondRoot.name().c_str()) != "New Entity 1") return 4;

    // 2. Rename, add components, and edit components capturing the original generation-safe root handle.
    const std::string originalRootName = root.name().c_str();
    history.execute(std::make_unique<Levi::LambdaCommand>(
        "Rename Root",
        [root, originalRootName]() {
            Levi::applyImmediateEntityEdit(root, [&](flecs::entity e) { e.set_name(originalRootName.c_str()); });
        },
        [root]() { Levi::applyImmediateEntityEdit(root, [](flecs::entity e) { e.set_name("Hero"); }); }));

    history.execute(std::make_unique<Levi::LambdaCommand>(
        "Add Position2D",
        [root]() { Levi::applyImmediateEntityEdit(root, [](flecs::entity e) { e.remove<Levi::Position2D>(); }); },
        [root]() {
            Levi::applyImmediateEntityEdit(root, [](flecs::entity e) { e.set<Levi::Position2D>({10.0f, 20.0f}); });
        }));

    history.execute(std::make_unique<Levi::LambdaCommand>(
        "Edit Position2D",
        [root]() {
            Levi::applyImmediateEntityEdit(root, [](flecs::entity e) { e.set<Levi::Position2D>({10.0f, 20.0f}); });
        },
        [root]() {
            Levi::applyImmediateEntityEdit(root, [](flecs::entity e) { e.set<Levi::Position2D>({45.0f, 90.0f}); });
        }));

    history.execute(std::make_unique<Levi::LambdaCommand>(
        "Add Sprite2D",
        [root]() { Levi::applyImmediateEntityEdit(root, [](flecs::entity e) { e.remove<Levi::Sprite2D>(); }); },
        [root]() {
            Levi::applyImmediateEntityEdit(
                root, [](flecs::entity e) { e.set<Levi::Sprite2D>({"assets/hero.png", {32.0f, 64.0f}}); });
        }));

    history.execute(std::make_unique<Levi::LambdaCommand>(
        "Add Health",
        [root, healthSchema]() {
            Levi::applyImmediateEntityEdit(root,
                                           [&](flecs::entity e) { e.remove<Levi::ScriptComponent>(healthSchema); });
        },
        [root, healthSchema]() {
            Levi::applyImmediateEntityEdit(root, [&](flecs::entity e) {
                Levi::ScriptComponent comp;
                comp.schemaName = "Health";
                comp.values["hp"] = 150;
                e.set<Levi::ScriptComponent>(healthSchema, comp);
            });
        }));

    // 3. Create a child under root, then rename and edit components using the child's original handle.
    auto createChildCmd = std::make_unique<Levi::CreateEntityCommand>(world, root);
    auto* createChildPtr = createChildCmd.get();
    history.execute(std::move(createChildCmd));

    flecs::entity child = createChildPtr->createdEntity();
    const flecs::entity_t childId = child.id();
    if (!child || !child.is_alive() || child.parent() != root) return 5;

    const std::string originalChildName = child.name().c_str();
    history.execute(std::make_unique<Levi::LambdaCommand>(
        "Rename Child",
        [child, originalChildName]() {
            Levi::applyImmediateEntityEdit(child, [&](flecs::entity e) { e.set_name(originalChildName.c_str()); });
        },
        [child]() { Levi::applyImmediateEntityEdit(child, [](flecs::entity e) { e.set_name("Shield"); }); }));

    history.execute(std::make_unique<Levi::LambdaCommand>(
        "Add Scale2D",
        [child]() { Levi::applyImmediateEntityEdit(child, [](flecs::entity e) { e.remove<Levi::Scale2D>(); }); },
        [child]() {
            Levi::applyImmediateEntityEdit(child, [](flecs::entity e) { e.set<Levi::Scale2D>({1.0f, 1.0f}); });
        }));

    history.execute(std::make_unique<Levi::LambdaCommand>(
        "Edit Scale2D",
        [child]() {
            Levi::applyImmediateEntityEdit(child, [](flecs::entity e) { e.set<Levi::Scale2D>({1.0f, 1.0f}); });
        },
        [child]() {
            Levi::applyImmediateEntityEdit(child, [](flecs::entity e) { e.set<Levi::Scale2D>({2.5f, 3.5f}); });
        }));

    const auto verifyRestoredChain = [&]() -> int {
        const auto restoredRoot = world.entity(rootId);
        const auto restoredSecondRoot = world.entity(secondRootId);
        const auto restoredChild = world.entity(childId);
        if (!restoredRoot.is_alive() || !restoredSecondRoot.is_alive() || !restoredChild.is_alive()) return 10;
        if (restoredRoot.id() != rootId || restoredChild.id() != childId) return 11;
        if (std::string(restoredRoot.name().c_str()) != "Hero") return 12;
        if (std::string(restoredSecondRoot.name().c_str()) != "New Entity 1") return 13;
        if (restoredChild.parent() != restoredRoot) return 14;
        if (std::string(restoredChild.name().c_str()) != "Shield") return 15;

        const auto* pos = restoredRoot.get<Levi::Position2D>();
        const auto* sprite = restoredRoot.get<Levi::Sprite2D>();
        const auto* health = restoredRoot.get<Levi::ScriptComponent>(healthSchema);
        const auto* scale = restoredChild.get<Levi::Scale2D>();
        if (!pos || pos->x != 45.0f || pos->y != 90.0f) return 16;
        if (!sprite || sprite->texturePath != "assets/hero.png" || sprite->size.x != 32.0f || sprite->size.y != 64.0f)
            return 17;
        if (!health || std::get<int>(health->values.at("hp")) != 150) return 18;
        if (!scale || scale->x != 2.5f || scale->y != 3.5f) return 19;
        return 0;
    };

    if (const int code = verifyRestoredChain(); code != 0) return code;

    // 4. Undo all the way back to before creation.
    while (history.canUndo()) {
        if (!history.undo()) return 20;
    }
    if (world.entity(rootId).is_alive() || world.entity(secondRootId).is_alive() || world.entity(childId).is_alive())
        return 21;

    // 5. Redo the entire chain in immediate mode and verify every edit re-applied to the restored handles.
    while (history.canRedo()) {
        if (!history.redo()) return 22;
    }
    if (const int code = verifyRestoredChain(); code != 0) return code + 20;

    // 6. Repeat full undo + redo inside a global deferred scope (matching EngineCore's editor UI callback).
    world.defer_begin();
    while (history.canUndo()) {
        if (!history.undo()) {
            world.defer_end();
            return 50;
        }
    }
    world.defer_end();

    if (world.entity(rootId).is_alive() || world.entity(secondRootId).is_alive() || world.entity(childId).is_alive())
        return 51;

    world.defer_begin();
    while (history.canRedo()) {
        if (!history.redo()) {
            world.defer_end();
            return 52;
        }
    }
    world.defer_end();

    if (const int code = verifyRestoredChain(); code != 0) return code + 50;

    return 0;
}
