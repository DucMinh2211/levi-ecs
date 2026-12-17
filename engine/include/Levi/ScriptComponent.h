#pragma once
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

    // This is the component that actually sits on the Flecs/EnTT entity
    struct ScriptComponent {
        std::string schemaName;
        std::unordered_map<std::string, ScriptValue> values;
    };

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

    // Marks Flecs entities that only serve as pair targets for dynamic Lua
    // component schemas. These are editor metadata, not scene entities.
    struct ScriptComponentSchemaTag {};

    class ScriptComponentRegistry {
    public:
        static ScriptComponentRegistry& getInstance() {
            static ScriptComponentRegistry instance;
            return instance;
        }

        void registerSchema(const ScriptComponentSchema& schema) { schemas_[schema.name] = schema; }

        const ScriptComponentSchema* getSchema(const std::string& name) const {
            auto it = schemas_.find(name);
            if (it != schemas_.end()) return &it->second;
            return nullptr;
        }

        const std::unordered_map<std::string, ScriptComponentSchema>& getSchemas() const { return schemas_; }

        void clear() { schemas_.clear(); }

    private:
        ScriptComponentRegistry() = default;
        std::unordered_map<std::string, ScriptComponentSchema> schemas_;
    };

} // namespace Levi
