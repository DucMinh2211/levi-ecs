#include "DeleteEntityCommand.h"

namespace Levi {

    DeleteEntityCommand::DeleteEntityCommand(flecs::entity root) : world_(root.world()), rootId_(root.id()) {
        if (!root || !root.is_alive()) return;

        capture(root, root.parent().id());
    }

    void DeleteEntityCommand::capture(flecs::entity entity, flecs::entity_t parentId) {
        EntitySnapshot snapshot;
        snapshot.id = entity.id();
        snapshot.parentId = parentId;
        snapshot.name = entity.name().c_str();

        ecs_world_t* world = world_;
        entity.each([&snapshot, entity, world](flecs::id componentId) {
            const flecs::id_t id = componentId.raw_id();

            // Hierarchy is restored parent-first below. Keeping the original
            // ChildOf pair here would point children at dead targets while the
            // subtree is being reconstructed.
            if (ECS_IS_PAIR(id) && ECS_PAIR_FIRST(id) == flecs::ChildOf) return;

            ComponentSnapshot component;
            component.id = id;
            component.typeId = ecs_get_typeid(world, id);

            if (component.typeId) {
                const ecs_type_info_t* typeInfo = ecs_get_type_info(world, id);
                const void* source = ecs_get_id(world, entity.id(), id);
                if (!typeInfo || !source) return;

                void* copy = ecs_value_new(world, component.typeId);
                if (!copy || ecs_value_copy(world, component.typeId, copy, source) != 0) {
                    if (copy) ecs_value_free(world, component.typeId, copy);
                    return;
                }

                component.size = typeInfo->size;
                const flecs::entity_t typeId = component.typeId;
                component.value = std::shared_ptr<void>(copy, [world, typeId](void* value) {
                    ecs_value_free(world, typeId, value);
                });
            }

            snapshot.components.push_back(std::move(component));
        });

        snapshots_.push_back(std::move(snapshot));
        entity.children([this](flecs::entity child) { capture(child, child.parent().id()); });
    }

    void DeleteEntityCommand::undo() {
        const bool wasDeferred = world_.is_deferred();
        if (wasDeferred) world_.defer_suspend();

        // First recreate the full subtree so arbitrary relationship targets can
        // safely point forward to descendants. Snapshots are parent-first, so
        // ChildOf targets are already alive when hierarchy is restored.
        for (const auto& snapshot : snapshots_) {
            world_.make_alive(flecs::strip_generation(snapshot.id));
            ecs_set_version(world_, snapshot.id);
            auto entity = world_.entity(snapshot.id);

            if (snapshot.parentId) {
                auto parent = world_.entity(snapshot.parentId);
                if (parent.is_alive()) entity.child_of(parent);
            }
            if (!snapshot.name.empty()) entity.set_name(snapshot.name.c_str());
        }

        // Restore data only after every entity is alive. This also covers
        // non-hierarchy pairs whose target is later in the captured subtree.
        for (const auto& snapshot : snapshots_) {
            auto entity = world_.entity(snapshot.id);
            for (const auto& component : snapshot.components) {
                if (component.typeId) {
                    ecs_set_id(world_, entity.id(), component.id, component.size, component.value.get());
                } else {
                    ecs_add_id(world_, entity.id(), component.id);
                }
            }
        }

        if (wasDeferred) world_.defer_resume();
    }

    void DeleteEntityCommand::redo() {
        if (!rootId_) return;
        auto root = world_.entity(rootId_);
        if (root.is_alive()) root.destruct();
    }

} // namespace Levi
