#pragma once
#include <flecs.h>
#include <optional>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

namespace Levi {

    enum class ScriptFieldType { Float, Int, String, Bool, AssetPath, Unknown };

    using ScriptValue = std::variant<float, int, std::string, bool>;

    struct ScriptField {
        std::string name;
        ScriptFieldType type = ScriptFieldType::Unknown;
        std::optional<ScriptValue> defaultValue = std::nullopt;
    };

    struct ScriptComponentSchema {
        std::string name;
        std::vector<ScriptField> fields;
    };

    // This is the component that actually sits on the Flecs entity.
    struct ScriptComponent {
        std::string schemaName;
        std::unordered_map<std::string, ScriptValue> values;
    };

    // Marks Flecs entities that only serve as pair targets or namespace scopes
    // for dynamic Lua component schemas. These are metadata, not scene entities.
    struct ScriptComponentSchemaTag {};

    inline constexpr const char* kScriptSchemaScopeName = "LeviScriptSchemas";

    inline bool scriptValueMatchesType(const ScriptValue& value, ScriptFieldType type) {
        switch (type) {
        case ScriptFieldType::Float:
            return std::holds_alternative<float>(value);
        case ScriptFieldType::Int:
            return std::holds_alternative<int>(value);
        case ScriptFieldType::String:
        case ScriptFieldType::AssetPath:
            return std::holds_alternative<std::string>(value);
        case ScriptFieldType::Bool:
            return std::holds_alternative<bool>(value);
        case ScriptFieldType::Unknown:
            return true;
        }
        return false;
    }

    inline ScriptValue defaultScriptFieldValue(const ScriptField& field) {
        switch (field.type) {
        case ScriptFieldType::Float:
            if (field.defaultValue) {
                if (const auto* f = std::get_if<float>(&*field.defaultValue)) return *f;
                if (const auto* i = std::get_if<int>(&*field.defaultValue)) return static_cast<float>(*i);
            }
            return 0.0f;
        case ScriptFieldType::Int:
            if (field.defaultValue) {
                if (const auto* i = std::get_if<int>(&*field.defaultValue)) return *i;
                if (const auto* f = std::get_if<float>(&*field.defaultValue)) return static_cast<int>(*f);
            }
            return 0;
        case ScriptFieldType::String:
        case ScriptFieldType::AssetPath:
            if (field.defaultValue) {
                if (const auto* s = std::get_if<std::string>(&*field.defaultValue)) return *s;
            }
            return std::string{};
        case ScriptFieldType::Bool:
            if (field.defaultValue) {
                if (const auto* b = std::get_if<bool>(&*field.defaultValue)) return *b;
            }
            return false;
        case ScriptFieldType::Unknown:
            return field.defaultValue.value_or(ScriptValue{0.0f});
        }
        return 0.0f;
    }

    inline bool initializeMissingScriptFields(ScriptComponent& component, const ScriptComponentSchema& schema) {
        bool modified = false;
        if (component.schemaName.empty()) {
            component.schemaName = schema.name;
            modified = true;
        }
        for (const auto& field : schema.fields) {
            if (field.type == ScriptFieldType::Unknown) continue;
            auto it = component.values.find(field.name);
            if (it == component.values.end() || !scriptValueMatchesType(it->second, field.type)) {
                component.values[field.name] = defaultScriptFieldValue(field);
                modified = true;
            }
        }
        return modified;
    }

    inline ScriptComponent makeDefaultScriptComponent(const ScriptComponentSchema& schema) {
        ScriptComponent component;
        component.schemaName = schema.name;
        initializeMissingScriptFields(component, schema);
        return component;
    }

    // Migrates all existing ScriptComponent instances of `schema.name` in `world`:
    // keeps values whose field name and variant type still match, initializes newly
    // added or type-changed fields from schema defaults, and drops removed fields.
    inline void migrateScriptComponents(flecs::world& world, const ScriptComponentSchema& schema) {
        const flecs::entity_t scopeId = ecs_lookup_child(world, 0, kScriptSchemaScopeName);
        if (scopeId == 0 || !ecs_is_alive(world, scopeId)) return;
        const flecs::entity_t schemaId = ecs_lookup_child(world, scopeId, schema.name.c_str());
        if (schemaId == 0 || !ecs_is_alive(world, schemaId)) return;

        auto schemaEntity = world.entity(schemaId);
        std::vector<flecs::entity_t> targets;
        auto q = world.query_builder().with<ScriptComponent>(schemaEntity).build();
        q.each([&targets](flecs::entity entity) { targets.push_back(entity.id()); });

        for (const auto entityId : targets) {
            auto entity = world.entity(entityId);
            if (!entity.is_alive()) continue;
            auto* comp = entity.get_mut<ScriptComponent>(schemaEntity);
            if (!comp) continue;

            std::unordered_map<std::string, ScriptValue> migrated;
            migrated.reserve(schema.fields.size());
            for (const auto& field : schema.fields) {
                if (field.type == ScriptFieldType::Unknown) continue;
                auto it = comp->values.find(field.name);
                if (it != comp->values.end() && scriptValueMatchesType(it->second, field.type)) {
                    migrated.emplace(field.name, std::move(it->second));
                } else {
                    migrated.emplace(field.name, defaultScriptFieldValue(field));
                }
            }
            comp->schemaName = schema.name;
            comp->values = std::move(migrated);
        }
    }

    class ScriptComponentRegistry {
    public:
        ScriptComponentRegistry() = default;

        void registerSchema(const ScriptComponentSchema& schema) { schemas_[schema.name] = schema; }

        void unregisterSchema(const std::string& name) { schemas_.erase(name); }

        const ScriptComponentSchema* getSchema(const std::string& name) const {
            auto it = schemas_.find(name);
            if (it != schemas_.end()) return &it->second;
            return nullptr;
        }

        const std::unordered_map<std::string, ScriptComponentSchema>& getSchemas() const { return schemas_; }

        void clear() { schemas_.clear(); }

    private:
        std::unordered_map<std::string, ScriptComponentSchema> schemas_;
    };

    // World-scoped registry accessors (stored as a Flecs world singleton so
    // multiple worlds or engine instances never share mutable global state).
    inline ScriptComponentRegistry& getScriptComponentRegistry(flecs::world& world) {
        return world.ensure<ScriptComponentRegistry>();
    }

    inline const ScriptComponentRegistry* tryGetScriptComponentRegistry(const flecs::world& world) {
        const ecs_entity_t compId = ecs_lookup_path_w_sep(world, 0, "Levi::ScriptComponentRegistry", "::", "::", false);
        if (compId == 0) return nullptr;
        return static_cast<const ScriptComponentRegistry*>(ecs_get_id(world, compId, compId));
    }

    inline flecs::entity ensureScriptSchemaScope(flecs::world& world) {
        auto scope = world.entity(kScriptSchemaScopeName);
        if (!scope.has<ScriptComponentSchemaTag>()) {
            scope.add<ScriptComponentSchemaTag>();
        }
        return scope;
    }

    inline flecs::entity findScriptSchemaEntity(const flecs::world& world, const std::string& schemaName) {
        if (schemaName.empty()) return flecs::entity::null();
        const flecs::entity_t scopeId = ecs_lookup_child(world, 0, kScriptSchemaScopeName);
        if (scopeId != 0 && ecs_is_alive(world, scopeId)) {
            const flecs::entity_t childId = ecs_lookup_child(world, scopeId, schemaName.c_str());
            if (childId != 0 && ecs_is_alive(world, childId)) {
                return flecs::entity(const_cast<ecs_world_t*>(world.c_ptr()), childId);
            }
        }
        return flecs::entity::null();
    }

    inline flecs::entity ensureScriptSchemaEntity(flecs::world& world, const std::string& schemaName) {
        if (schemaName.empty()) return flecs::entity::null();
        if (auto existing = findScriptSchemaEntity(world, schemaName)) {
            if (!existing.has<ScriptComponentSchemaTag>()) existing.add<ScriptComponentSchemaTag>();
            return existing;
        }
        auto scope = ensureScriptSchemaScope(world);
        auto entity = world.entity().child_of(scope);
        entity.set_name(schemaName.c_str());
        entity.add<ScriptComponentSchemaTag>();
        return entity;
    }

    inline void clearScriptSchemaEntities(flecs::world& world) {
        const flecs::entity_t scopeId = ecs_lookup_child(world, 0, kScriptSchemaScopeName);
        if (scopeId == 0 || !ecs_is_alive(world, scopeId)) return;

        auto scope = world.entity(scopeId);
        std::vector<flecs::entity_t> children;
        scope.children([&children](flecs::entity child) { children.push_back(child.id()); });
        for (const auto id : children) {
            auto child = world.entity(id);
            if (child.is_alive()) child.destruct();
        }
    }

} // namespace Levi
