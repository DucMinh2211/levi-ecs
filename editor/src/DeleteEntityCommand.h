#pragma once

#include "UndoRedoManager.h"

#include <flecs.h>

#include <memory>
#include <string>
#include <vector>

namespace Levi {

    class DeleteEntityCommand final : public EditorCommand {
    public:
        explicit DeleteEntityCommand(flecs::entity root);

        void undo() override;
        void redo() override;
        const std::string& name() const override { return name_; }

    private:
        struct ComponentSnapshot {
            flecs::id_t id = 0;
            flecs::entity_t typeId = 0;
            std::size_t size = 0;
            std::shared_ptr<void> value;
        };

        struct EntitySnapshot {
            flecs::entity_t id = 0;
            flecs::entity_t parentId = 0;
            std::string name;
            std::vector<ComponentSnapshot> components;
        };

        void capture(flecs::entity entity, flecs::entity_t parentId);

        std::string name_ = "Delete Entity";
        flecs::world world_;
        flecs::entity_t rootId_ = 0;
        std::vector<EntitySnapshot> snapshots_;
    };

} // namespace Levi
