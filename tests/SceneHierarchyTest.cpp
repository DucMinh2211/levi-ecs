#include "ImGuiTestHarness.h"

#include "SceneHierarchy.h"
#include "UndoRedoManager.h"

#include <flecs.h>

#include <string>
#include <vector>

int main() {
    LeviTest::HeadlessImGuiHarness ui;
    flecs::world world;
    Levi::UndoRedoManager history;
    Levi::SceneHierarchy hierarchy;

    auto player = world.entity("Player");
    auto weapon = world.entity("Weapon").child_of(player);
    auto enemy = world.entity("Enemy");

    const auto renderPanel = [&]() {
        ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(360.0f, 520.0f), ImGuiCond_Always);
        hierarchy.render(world, history);
    };

    ui.idleFrames(2, renderPanel);

    ImGuiWindow* hierarchyWin = ImGui::FindWindowByName("Scene Hierarchy");
    if (!hierarchyWin) return 1;

    const auto locateTreeNode = [&](flecs::entity entity, ImGuiID parentScopeId = 0) {
        const ImGuiID scopeId = parentScopeId != 0 ? parentScopeId : hierarchyWin->ID;
        const void* ptr = (void*)(uintptr_t)entity.id();
        const ImGuiID nodeId = ImHashData(&ptr, sizeof(ptr), scopeId);
        return ui.locateItemRect(nodeId, renderPanel);
    };
    const auto treeNodeId = [&](flecs::entity entity, ImGuiID parentScopeId = 0) {
        const ImGuiID scopeId = parentScopeId != 0 ? parentScopeId : hierarchyWin->ID;
        const void* ptr = (void*)(uintptr_t)entity.id();
        return ImHashData(&ptr, sizeof(ptr), scopeId);
    };

    // 1. Select an entity by clicking its label.
    auto enemyRect = locateTreeNode(enemy);
    if (!enemyRect) return 2;
    ui.clickAt(enemyRect->GetCenter(), ImGuiMouseButton_Left, renderPanel);
    if (hierarchy.getSelectedEntity() != enemy) return 3;

    // 2. Expand a parent node by clicking its arrow without stealing selection from Enemy.
    auto playerRect = locateTreeNode(player);
    if (!playerRect) return 4;
    const ImGuiID playerNodeId = treeNodeId(player);
    if (locateTreeNode(weapon, playerNodeId).has_value()) return 5; // Weapon should be hidden before expanding Player.

    const ImVec2 arrowCenter(playerRect->Min.x + ImGui::GetFontSize() * 0.5f, playerRect->GetCenter().y);
    ui.clickAt(arrowCenter, ImGuiMouseButton_Left, renderPanel);
    if (hierarchy.getSelectedEntity() != enemy) return 6; // Toggling arrow must not overwrite selection!

    auto weaponRect = locateTreeNode(weapon, playerNodeId);
    if (!weaponRect) return 7; // Expanding Player must reveal Weapon.

    // Clicking Weapon's label selects Weapon.
    ui.clickAt(weaponRect->GetCenter(), ImGuiMouseButton_Left, renderPanel);
    if (hierarchy.getSelectedEntity() != weapon) return 8;

    // 3. Entity right-click context menu -> Create Child (must not be hijacked by background context menu).
    enemyRect = locateTreeNode(enemy);
    if (!enemyRect) return 9;
    ui.clickAt(enemyRect->GetCenter(), ImGuiMouseButton_Right, renderPanel);

    ImGuiWindow* popupWin = LeviTest::HeadlessImGuiHarness::findOpenPopupWindow();
    if (!popupWin) return 10;

    auto createChildMenuRect = ui.locateItemRect(popupWin->GetID("Create Child"), renderPanel);
    if (!createChildMenuRect) return 11;
    ui.clickAt(createChildMenuRect->GetCenter(), ImGuiMouseButton_Left, renderPanel);

    std::vector<flecs::entity> enemyChildren;
    enemy.children([&](flecs::entity child) { enemyChildren.push_back(child); });
    if (enemyChildren.size() != 1 || !enemyChildren[0].is_alive()) return 12;
    const flecs::entity createdChild = enemyChildren[0];

    // Expand Enemy via its arrow and confirm the newly created child is visible in the tree.
    enemyRect = locateTreeNode(enemy);
    if (!enemyRect) return 13;
    const ImGuiID enemyNodeId = treeNodeId(enemy);
    ui.clickAt(ImVec2(enemyRect->Min.x + ImGui::GetFontSize() * 0.5f, enemyRect->GetCenter().y), ImGuiMouseButton_Left,
               renderPanel);
    if (!locateTreeNode(createdChild, enemyNodeId).has_value()) return 14;

    // 4. Empty-background left click deselects the currently selected entity.
    const ImVec2 emptySpace(hierarchyWin->Pos.x + hierarchyWin->Size.x * 0.5f,
                            hierarchyWin->Pos.y + hierarchyWin->Size.y - 30.0f);
    ui.clickAt(emptySpace, ImGuiMouseButton_Left, renderPanel);
    if (hierarchy.getSelectedEntity() != flecs::entity::null()) return 15;

    // 5. Empty-background right-click context menu -> Create New Entity.
    ui.clickAt(emptySpace, ImGuiMouseButton_Right, renderPanel);
    popupWin = LeviTest::HeadlessImGuiHarness::findOpenPopupWindow();
    if (!popupWin) return 16;

    auto createRootMenuRect = ui.locateItemRect(popupWin->GetID("Create New Entity"), renderPanel);
    if (!createRootMenuRect) return 17;
    ui.clickAt(createRootMenuRect->GetCenter(), ImGuiMouseButton_Left, renderPanel);

    auto newRoot = world.lookup("New Entity");
    if (!newRoot || !newRoot.is_alive()) return 18;

    // 6. Select newRoot and delete via toolbar Delete button, then undo and delete via Delete key, plus context delete.
    auto newRootRect = locateTreeNode(newRoot);
    if (!newRootRect) return 19;
    ui.clickAt(newRootRect->GetCenter(), ImGuiMouseButton_Left, renderPanel);
    if (hierarchy.getSelectedEntity() != newRoot) return 20;

    auto deleteButtonRect = ui.locateItemRect(hierarchyWin->GetID("Delete"), renderPanel);
    if (!deleteButtonRect) return 21;
    const flecs::entity_t newRootId = newRoot.id();
    ui.clickAt(deleteButtonRect->GetCenter(), ImGuiMouseButton_Left, renderPanel);
    if (world.entity(newRootId).is_alive() || hierarchy.getSelectedEntity() != flecs::entity::null()) return 22;

    if (!history.undo() || !world.entity(newRootId).is_alive()) return 23;
    newRoot = world.entity(newRootId);
    newRootRect = locateTreeNode(newRoot);
    if (!newRootRect) return 24;
    ui.clickAt(newRootRect->GetCenter(), ImGuiMouseButton_Left, renderPanel);
    if (hierarchy.getSelectedEntity() != newRoot) return 25;

    ui.pressKey(ImGuiKey_Delete, renderPanel);
    if (world.entity(newRootId).is_alive() || hierarchy.getSelectedEntity() != flecs::entity::null()) return 26;

    // Context-menu Delete Entity on Enemy while Player is selected keeps Player selected.
    playerRect = locateTreeNode(player);
    if (!playerRect) return 27;
    ui.clickAt(ImVec2(playerRect->GetCenter().x + 40.0f, playerRect->GetCenter().y), ImGuiMouseButton_Left,
               renderPanel);
    if (hierarchy.getSelectedEntity() != player) return 28;

    enemyRect = locateTreeNode(enemy);
    if (!enemyRect) return 29;
    const flecs::entity_t enemyId = enemy.id();
    ui.clickAt(enemyRect->GetCenter(), ImGuiMouseButton_Right, renderPanel);
    popupWin = LeviTest::HeadlessImGuiHarness::findOpenPopupWindow();
    if (!popupWin) return 30;
    auto deleteMenuRect = ui.locateItemRect(popupWin->GetID("Delete Entity"), renderPanel);
    if (!deleteMenuRect) return 31;
    ui.clickAt(deleteMenuRect->GetCenter(), ImGuiMouseButton_Left, renderPanel);

    if (world.entity(enemyId).is_alive()) return 32;
    if (hierarchy.getSelectedEntity() != player) return 33;

    return 0;
}
