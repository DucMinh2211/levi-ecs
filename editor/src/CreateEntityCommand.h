#pragma once

#include "UndoRedoManager.h"

#include <flecs.h>

#include <string>

namespace Levi {

    class CreateEntityCommand final : public EditorCommand {
    public:
        explicit CreateEntityCommand(flecs::world world, flecs::entity parent = {});

        void undo() override;
        void redo() override;
        const std::string& name() const override { return name_; }

        flecs::entity_t createdEntityId() const { return entityId_; }
        flecs::entity createdEntity() const;

    private:
        std::string chooseUniqueDefaultName(flecs::entity_t parentId) const;

        std::string name_;
        flecs::world world_;
        flecs::entity_t parentId_ = 0;
        flecs::entity_t entityId_ = 0;
        std::string initialName_;
        bool initialized_ = false;
    };

} // namespace Levi
