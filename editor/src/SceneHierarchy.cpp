#include "SceneHierarchy.h"
#include "CreateEntityCommand.h"
#include "DeleteEntityCommand.h"
#include "Levi/ScriptComponent.h"
#include "flecs/addons/cpp/c_types.hpp"
#include <imgui.h>
#include <memory>
#include <vector>

namespace Levi {

    namespace {
        bool isVisibleSceneEntity(flecs::entity entity) {
            if (!entity || !entity.is_alive()) return false;
            if (flecs::strip_generation(entity.id()) < EcsFirstUserEntityId) return false;
            const std::string path = entity.path().c_str();
            if (path.rfind("::flecs", 0) == 0) return false;

            const std::string name = entity.name().c_str();
            if (name.empty() && !entity.parent()) return false;
            if (!name.empty() && name[0] == '$') return false;
            if (entity.has(flecs::Module) || entity.has<flecs::Component>() || entity.has(flecs::System)) return false;
            if (name == "World" || name == "Query" || name == "Observer") return false;

            // Script schemas use Flecs entities as pair targets. They are ECS
            // metadata, not scene objects, so keep them out of the hierarchy.
            return !entity.has<ScriptComponentSchemaTag>() &&
                   (name.empty() || ScriptComponentRegistry::getInstance().getSchema(name) == nullptr);
        }
    } // namespace

    void SceneHierarchy::render(flecs::world& world, UndoRedoManager& history) {
        history_ = &history;
        // Pre-register the schema tag component before iterating queries so lazy
        // Flecs component registration never mutates a locked table during each().
        (void)world.component<ScriptComponentSchemaTag>();
        ImGui::Begin("Scene Hierarchy");

        if (selectedEntity_ && !selectedEntity_.is_alive()) selectedEntity_ = flecs::entity::null();
        const bool popupWasOpen = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);

        if (ImGui::Button("Create Entity")) {
            history.execute(std::make_unique<CreateEntityCommand>(world));
        }

        ImGui::SameLine();
        const bool canDelete = selectedEntity_ && selectedEntity_.is_alive();
        ImGui::BeginDisabled(!canDelete);
        const bool deleteButtonPressed = ImGui::Button("Delete");
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip(canDelete ? "Delete selected entity (Delete)" : "Select an entity to delete it");
        }

        const bool deleteKeyPressed = canDelete && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
                                      !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Delete, false);
        if (deleteButtonPressed || deleteKeyPressed) {
            auto entity = selectedEntity_;
            selectedEntity_ = flecs::entity::null();
            history.execute(std::make_unique<DeleteEntityCommand>(entity));
        }

        ImGui::Separator();

        // Collect visible root entities before drawing so context-menu mutations
        // never execute while a Flecs query table lock is held.
        std::vector<flecs::entity> roots;
        auto q = world.query_builder().without(flecs::ChildOf, flecs::Wildcard).build();
        q.each([&roots](flecs::entity e) {
            if (isVisibleSceneEntity(e)) roots.push_back(e);
        });
        for (const auto& root : roots) {
            if (root.is_alive()) drawEntityNode(root);
        }

        // Right-click on empty window background only (do not override item context menus)
        if (ImGui::BeginPopupContextWindow(nullptr,
                                           ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
            if (ImGui::MenuItem("Create New Entity")) {
                history.execute(std::make_unique<CreateEntityCommand>(world));
            }
            ImGui::EndPopup();
        }

        const bool popupIsOpen = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);

        // Click on empty space to deselect without interfering with items, popups, or drag operations
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered() &&
            !ImGui::IsAnyItemActive() && !popupWasOpen && !popupIsOpen && ImGui::GetDragDropPayload() == nullptr) {
            selectedEntity_ = flecs::entity::null();
        }

        ImGui::End();
    }

    void SceneHierarchy::drawEntityNode(flecs::entity e) {
        // Get entity name or ID
        std::string label = e.name().length() > 0 ? e.name().c_str() : "Entity " + std::to_string(e.id());

        ImGuiTreeNodeFlags flags =
            ((selectedEntity_ == e) ? ImGuiTreeNodeFlags_Selected : 0) | ImGuiTreeNodeFlags_OpenOnArrow;
        flags |= ImGuiTreeNodeFlags_SpanAvailWidth;

        // Snapshot visible children up front so context-menu create/delete actions
        // do not mutate the world inside an active Flecs child iteration lock.
        std::vector<flecs::entity> visibleChildren;
        e.children([&](flecs::entity child) {
            if (isVisibleSceneEntity(child)) visibleChildren.push_back(child);
        });
        const bool hasChildren = !visibleChildren.empty();

        if (!hasChildren) {
            flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
        }

        bool opened = ImGui::TreeNodeEx((void*)(uintptr_t)e.id(), flags, "%s", label.c_str());

        if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) {
            selectedEntity_ = e;
        }

        // Entity context menu
        if (ImGui::BeginPopupContextItem()) {
            if (ImGui::MenuItem("Create Child")) {
                history_->execute(std::make_unique<CreateEntityCommand>(e.world(), e));
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Delete Entity")) {
                history_->execute(std::make_unique<DeleteEntityCommand>(e));
                if (selectedEntity_ && (!selectedEntity_.is_alive() || selectedEntity_ == e)) {
                    selectedEntity_ = flecs::entity::null();
                }
            }
            ImGui::EndPopup();
        }

        if (opened && hasChildren) {
            for (const auto& child : visibleChildren) {
                if (child.is_alive() && isVisibleSceneEntity(child)) drawEntityNode(child);
            }
            ImGui::TreePop();
        }
    }

} // namespace Levi
