#pragma once

#include "UndoRedoManager.h"

#include <flecs.h>
#include <imgui.h>

#include <any>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Levi {

    // Normalizes an asset path so paths inside projectPath become clean generic
    // project-relative paths, while paths outside projectPath are preserved.
    std::string normalizeProjectAssetPath(const std::string& rawPath, const std::string& projectPath);

    // Executes a mutation immediately on a live entity, temporarily suspending
    // deferred mode if the world is inside a UI defer block.
    template <typename Fn> void applyImmediateEntityEdit(flecs::entity target, Fn&& fn) {
        if (!target) return;
        auto world = target.world();
        const bool wasDeferred = world.is_deferred();
        if (wasDeferred) world.defer_suspend();
        if (target.is_alive()) {
            std::forward<Fn>(fn)(target);
        }
        if (wasDeferred) world.defer_resume();
    }

    class InspectorEditTracker {
    public:
        void beginFrame(flecs::entity entity);
        void endFrame();
        void clear();

        std::size_t pendingEditCount() const { return editStartValues_.size(); }

        template <typename T, typename Setter, typename Equal = std::equal_to<T>>
        void trackWidgetEdit(flecs::entity entity, UndoRedoManager& history, const std::string& commandName,
                             const T& valueBeforeWidget, const T& currentValue, Setter setter, Equal equal = {}) {
            const ImGuiID itemId = ImGui::GetItemID();
            if (ImGui::IsItemActivated() && itemId != 0) {
                editStartValues_[itemId] = valueBeforeWidget;
            }
            if (ImGui::IsItemActive() && itemId != 0) {
                activeItemsThisFrame_.insert(itemId);
            }
            if (!ImGui::IsItemDeactivated() || itemId == 0) return;

            auto start = editStartValues_.find(itemId);
            if (start == editStartValues_.end()) return;

            T previousValue = std::any_cast<T>(std::move(start->second));
            editStartValues_.erase(start);

            if (!ImGui::IsItemDeactivatedAfterEdit() || equal(previousValue, currentValue)) return;

            T afterValue = currentValue;
            history.record(std::make_unique<LambdaCommand>(
                commandName,
                [entity, previousValue, setter]() {
                    applyImmediateEntityEdit(entity, [&](flecs::entity target) { setter(target, previousValue); });
                },
                [entity, afterValue, setter]() {
                    applyImmediateEntityEdit(entity, [&](flecs::entity target) { setter(target, afterValue); });
                }));
        }

        template <typename T, typename Setter, typename Equal = std::equal_to<T>>
        void recordImmediateEdit(flecs::entity entity, UndoRedoManager& history, const std::string& commandName,
                                 const T& previousValue, const T& currentValue, Setter setter, Equal equal = {},
                                 ImGuiID clearItemId = 0) {
            if (clearItemId != 0) {
                editStartValues_.erase(clearItemId);
                activeItemsThisFrame_.erase(clearItemId);
            }
            if (equal(previousValue, currentValue)) return;

            history.record(std::make_unique<LambdaCommand>(
                commandName,
                [entity, previousValue, setter]() {
                    applyImmediateEntityEdit(entity, [&](flecs::entity target) { setter(target, previousValue); });
                },
                [entity, currentValue, setter]() {
                    applyImmediateEntityEdit(entity, [&](flecs::entity target) { setter(target, currentValue); });
                }));
        }

        // Renders an arbitrary-length asset path input field with drag-and-drop
        // support. Returns true when a drag-and-drop payload committed a change.
        bool drawAssetPathField(const char* label, std::string& path, const std::string& projectPath,
                                ImGuiID* outInputItemId = nullptr);

    private:
        flecs::entity_t trackedEntityId_ = 0;
        std::unordered_map<ImGuiID, std::any> editStartValues_;
        std::unordered_set<ImGuiID> activeItemsThisFrame_;
    };

    struct ComponentEditContext {
        const std::string& projectPath;
        UndoRedoManager& history;
        InspectorEditTracker& tracker;
    };

    struct ComponentEditorEntry {
        std::string id;
        std::string displayName;
        std::vector<std::string> dependencies;
        std::function<bool(flecs::entity)> has;
        std::function<void(flecs::entity, UndoRedoManager&)> add;
        std::function<void(flecs::entity, UndoRedoManager&)> remove;
        std::function<void(flecs::entity, ComponentEditContext&)> render;
    };

    class ComponentEditorRegistry {
    public:
        ComponentEditorRegistry() = default;

        static ComponentEditorRegistry createDefault();

        void registerComponent(ComponentEditorEntry entry);
        const ComponentEditorEntry* find(const std::string& id) const;
        const std::vector<ComponentEditorEntry>& entries() const { return entries_; }

    private:
        std::vector<ComponentEditorEntry> entries_;
    };

} // namespace Levi
