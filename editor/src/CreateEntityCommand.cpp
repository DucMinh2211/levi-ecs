#include "CreateEntityCommand.h"

#include "Levi/ComponentRegistry.h"

namespace Levi {

    CreateEntityCommand::CreateEntityCommand(flecs::world world, flecs::entity parent)
        : name_(parent ? "Create Child" : "Create Entity"), world_(std::move(world)),
          parentId_(parent ? parent.id() : 0) {}

    flecs::entity CreateEntityCommand::createdEntity() const {
        if (!entityId_) return flecs::entity::null();
        return world_.entity(entityId_);
    }

    std::string CreateEntityCommand::chooseUniqueDefaultName(flecs::entity_t parentId) const {
        const std::string baseName = "New Entity";
        const auto isTaken = [this, parentId](const std::string& candidate) {
            const flecs::entity_t existing = ecs_lookup_child(world_, parentId, candidate.c_str());
            return existing != 0 && existing != entityId_ && ecs_is_alive(world_, existing);
        };

        if (!isTaken(baseName)) return baseName;
        for (std::size_t suffix = 1;; ++suffix) {
            const std::string candidate = baseName + " " + std::to_string(suffix);
            if (!isTaken(candidate)) return candidate;
        }
    }

    void CreateEntityCommand::undo() {
        if (!entityId_) return;

        const bool wasDeferred = world_.is_deferred();
        if (wasDeferred) world_.defer_suspend();

        auto entity = world_.entity(entityId_);
        if (entity.is_alive()) entity.destruct();

        if (wasDeferred) world_.defer_resume();
    }

    void CreateEntityCommand::redo() {
        const bool wasDeferred = world_.is_deferred();
        if (wasDeferred) world_.defer_suspend();

        flecs::entity entity;
        if (!initialized_) {
            entity = markSceneEntity(world_.entity());
            entityId_ = entity.id();
            initialName_ = chooseUniqueDefaultName(parentId_);
            initialized_ = true;
        } else {
            // Restore the exact generation-safe entity ID so downstream edit and
            // add-component commands on the redo stack still resolve to a live entity.
            world_.make_alive(flecs::strip_generation(entityId_));
            ecs_set_version(world_, entityId_);
            entity = markSceneEntity(world_.entity(entityId_));
        }

        flecs::entity_t activeParentId = 0;
        if (parentId_) {
            auto parent = world_.entity(parentId_);
            if (parent.is_alive()) {
                entity.child_of(parent);
                activeParentId = parent.id();
            }
        }

        if (!initialName_.empty()) {
            const flecs::entity_t existing = ecs_lookup_child(world_, activeParentId, initialName_.c_str());
            if (existing == 0 || existing == entityId_ || !ecs_is_alive(world_, existing)) {
                entity.set_name(initialName_.c_str());
            } else {
                entity.set_name(chooseUniqueDefaultName(activeParentId).c_str());
            }
        }

        if (wasDeferred) world_.defer_resume();
    }

} // namespace Levi
