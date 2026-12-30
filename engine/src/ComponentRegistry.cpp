#include "Levi/ComponentRegistry.h"

#include <algorithm>
#include <cmath>

namespace Levi {

    namespace {

        JsonValue vectorToJson(const Vector2& v) {
            return JsonValue::Array{JsonValue(v.x), JsonValue(v.y)};
        }

        Vector2 jsonToVector(const JsonValue& node) {
            const auto& arr = node.array();
            if (arr.size() != 2) throw std::runtime_error("expected 2-element vector");
            const float x = static_cast<float>(arr[0].number());
            const float y = static_cast<float>(arr[1].number());
            if (!std::isfinite(x) || !std::isfinite(y)) throw std::runtime_error("vector contains non-finite value");
            return {x, y};
        }

        float finiteFloat(const JsonValue& node) {
            const float value = static_cast<float>(node.number());
            if (!std::isfinite(value)) throw std::runtime_error("non-finite float value");
            return value;
        }

        float finiteBinaryFloat(BinaryReader& reader) {
            const float value = reader.readF32();
            if (!std::isfinite(value)) throw std::runtime_error("non-finite binary float value");
            return value;
        }

        void writeVectorBinary(BinaryWriter& writer, const Vector2& v) {
            writer.writeF32(v.x);
            writer.writeF32(v.y);
        }

        Vector2 readVectorBinary(BinaryReader& reader) {
            const float x = finiteBinaryFloat(reader);
            const float y = finiteBinaryFloat(reader);
            return {x, y};
        }

        PivotType validatePivotType(int raw) {
            if (raw == static_cast<int>(PivotType::Percent)) return PivotType::Percent;
            if (raw == static_cast<int>(PivotType::Pixel)) return PivotType::Pixel;
            throw std::runtime_error("invalid PivotType enum value");
        }

        RigidBodyType2D validateRigidBodyType(int raw) {
            if (raw == static_cast<int>(RigidBodyType2D::Static)) return RigidBodyType2D::Static;
            if (raw == static_cast<int>(RigidBodyType2D::Kinematic)) return RigidBodyType2D::Kinematic;
            if (raw == static_cast<int>(RigidBodyType2D::Dynamic)) return RigidBodyType2D::Dynamic;
            throw std::runtime_error("invalid RigidBodyType2D enum value");
        }

    } // namespace

    void ComponentRegistry::registerComponent(ComponentCodec codec) {
        auto existing = std::find_if(components_.begin(), components_.end(),
                                     [&codec](const ComponentCodec& item) { return item.name == codec.name; });
        if (existing != components_.end()) {
            *existing = std::move(codec);
        } else {
            components_.push_back(std::move(codec));
        }
    }

    const ComponentCodec* ComponentRegistry::findComponent(const std::string& name) const {
        auto it = std::find_if(components_.begin(), components_.end(),
                               [&name](const ComponentCodec& item) { return item.name == name; });
        return it != components_.end() ? &(*it) : nullptr;
    }

    void ComponentRegistry::registerTagMetadata(TagMetadata meta) {
        auto existing = std::find_if(tags_.begin(), tags_.end(),
                                     [&meta](const TagMetadata& item) { return item.name == meta.name; });
        if (existing != tags_.end()) {
            *existing = std::move(meta);
        } else {
            tags_.push_back(std::move(meta));
        }
    }

    const TagMetadata* ComponentRegistry::findTag(const std::string& name) const {
        auto it =
            std::find_if(tags_.begin(), tags_.end(), [&name](const TagMetadata& item) { return item.name == name; });
        return it != tags_.end() ? &(*it) : nullptr;
    }

    void ComponentRegistry::registerRelationshipMetadata(RelationshipMetadata meta) {
        auto existing = std::find_if(relationships_.begin(), relationships_.end(),
                                     [&meta](const RelationshipMetadata& item) { return item.name == meta.name; });
        if (existing != relationships_.end()) {
            *existing = std::move(meta);
        } else {
            relationships_.push_back(std::move(meta));
        }
    }

    const RelationshipMetadata* ComponentRegistry::findRelationship(const std::string& name) const {
        auto it = std::find_if(relationships_.begin(), relationships_.end(),
                               [&name](const RelationshipMetadata& item) { return item.name == name; });
        return it != relationships_.end() ? &(*it) : nullptr;
    }

    void ComponentRegistry::registerBuiltins(ComponentRegistry& registry) {
        registry.registerComponent({
            "Position2D",
            [](flecs::query_builder<>& b) { b.with<Position2D>(); },
            [](flecs::entity e) { return e.has<Position2D>(); },
            [](flecs::entity e) -> std::optional<JsonValue> {
                if (const auto* v = e.get<Position2D>()) return vectorToJson(*v);
                return std::nullopt;
            },
            [](flecs::entity e, const JsonValue& json) {
                const auto v = jsonToVector(json);
                e.set<Position2D>({v.x, v.y});
            },
            [](flecs::entity e, BinaryWriter& w) { writeVectorBinary(w, *e.get<Position2D>()); },
            [](flecs::entity e, BinaryReader& r) {
                const auto v = readVectorBinary(r);
                e.set<Position2D>({v.x, v.y});
            },
        });

        registry.registerComponent({
            "Scale2D",
            [](flecs::query_builder<>& b) { b.with<Scale2D>(); },
            [](flecs::entity e) { return e.has<Scale2D>(); },
            [](flecs::entity e) -> std::optional<JsonValue> {
                if (const auto* v = e.get<Scale2D>()) return vectorToJson(*v);
                return std::nullopt;
            },
            [](flecs::entity e, const JsonValue& json) {
                const auto v = jsonToVector(json);
                e.set<Scale2D>({v.x, v.y});
            },
            [](flecs::entity e, BinaryWriter& w) { writeVectorBinary(w, *e.get<Scale2D>()); },
            [](flecs::entity e, BinaryReader& r) {
                const auto v = readVectorBinary(r);
                e.set<Scale2D>({v.x, v.y});
            },
        });

        registry.registerComponent({
            "Rotation2D",
            [](flecs::query_builder<>& b) { b.with<Rotation2D>(); },
            [](flecs::entity e) { return e.has<Rotation2D>(); },
            [](flecs::entity e) -> std::optional<JsonValue> {
                if (const auto* v = e.get<Rotation2D>()) {
                    return JsonValue::Array{JsonValue(v->angle), vectorToJson(v->pivot),
                                            JsonValue(static_cast<int>(v->pivotType))};
                }
                return std::nullopt;
            },
            [](flecs::entity e, const JsonValue& json) {
                const auto& arr = json.array();
                if (arr.size() != 3) throw std::runtime_error("invalid Rotation2D json");
                e.set<Rotation2D>(
                    {finiteFloat(arr[0]), jsonToVector(arr[1]), validatePivotType(static_cast<int>(arr[2].number()))});
            },
            [](flecs::entity e, BinaryWriter& w) {
                const auto* v = e.get<Rotation2D>();
                w.writeF32(v->angle);
                writeVectorBinary(w, v->pivot);
                w.writeU8(static_cast<std::uint8_t>(v->pivotType));
            },
            [](flecs::entity e, BinaryReader& r) {
                const float angle = finiteBinaryFloat(r);
                const Vector2 pivot = readVectorBinary(r);
                const PivotType pivotType = validatePivotType(static_cast<int>(r.readU8()));
                e.set<Rotation2D>({angle, pivot, pivotType});
            },
        });

        registry.registerComponent({
            "Sprite2D",
            [](flecs::query_builder<>& b) { b.with<Sprite2D>(); },
            [](flecs::entity e) { return e.has<Sprite2D>(); },
            [](flecs::entity e) -> std::optional<JsonValue> {
                if (const auto* v = e.get<Sprite2D>()) {
                    JsonValue::Object obj;
                    obj["texture"] = JsonValue(v->texturePath);
                    obj["size"] = vectorToJson(v->size);
                    return JsonValue(std::move(obj));
                }
                return std::nullopt;
            },
            [](flecs::entity e, const JsonValue& json) {
                e.set<Sprite2D>({json.at("texture").string(), jsonToVector(json.at("size"))});
            },
            [](flecs::entity e, BinaryWriter& w) {
                const auto* v = e.get<Sprite2D>();
                w.writeString(v->texturePath);
                writeVectorBinary(w, v->size);
            },
            [](flecs::entity e, BinaryReader& r) {
                const std::string texture = r.readString();
                const Vector2 size = readVectorBinary(r);
                e.set<Sprite2D>({texture, size});
            },
        });

        registry.registerComponent({
            "AABBCollider2D",
            [](flecs::query_builder<>& b) { b.with<AABBCollider2D>(); },
            [](flecs::entity e) { return e.has<AABBCollider2D>(); },
            [](flecs::entity e) -> std::optional<JsonValue> {
                if (const auto* v = e.get<AABBCollider2D>()) {
                    JsonValue::Object obj;
                    obj["size"] = vectorToJson(v->size);
                    obj["offset"] = vectorToJson(v->offset);
                    return JsonValue(std::move(obj));
                }
                return std::nullopt;
            },
            [](flecs::entity e, const JsonValue& json) {
                e.set<AABBCollider2D>({jsonToVector(json.at("size")), jsonToVector(json.at("offset"))});
            },
            [](flecs::entity e, BinaryWriter& w) {
                const auto* v = e.get<AABBCollider2D>();
                writeVectorBinary(w, v->size);
                writeVectorBinary(w, v->offset);
            },
            [](flecs::entity e, BinaryReader& r) {
                const Vector2 size = readVectorBinary(r);
                const Vector2 offset = readVectorBinary(r);
                e.set<AABBCollider2D>({size, offset});
            },
        });

        registry.registerComponent({
            "CircleCollider2D",
            [](flecs::query_builder<>& b) { b.with<CircleCollider2D>(); },
            [](flecs::entity e) { return e.has<CircleCollider2D>(); },
            [](flecs::entity e) -> std::optional<JsonValue> {
                if (const auto* v = e.get<CircleCollider2D>()) {
                    JsonValue::Object obj;
                    obj["radius"] = JsonValue(v->radius);
                    obj["offset"] = vectorToJson(v->offset);
                    return JsonValue(std::move(obj));
                }
                return std::nullopt;
            },
            [](flecs::entity e, const JsonValue& json) {
                e.set<CircleCollider2D>({finiteFloat(json.at("radius")), jsonToVector(json.at("offset"))});
            },
            [](flecs::entity e, BinaryWriter& w) {
                const auto* v = e.get<CircleCollider2D>();
                w.writeF32(v->radius);
                writeVectorBinary(w, v->offset);
            },
            [](flecs::entity e, BinaryReader& r) {
                const float radius = finiteBinaryFloat(r);
                const Vector2 offset = readVectorBinary(r);
                e.set<CircleCollider2D>({radius, offset});
            },
        });

        registry.registerComponent({
            "RigidBody2D",
            [](flecs::query_builder<>& b) { b.with<RigidBody2D>(); },
            [](flecs::entity e) { return e.has<RigidBody2D>(); },
            [](flecs::entity e) -> std::optional<JsonValue> {
                if (const auto* v = e.get<RigidBody2D>()) {
                    JsonValue::Object obj;
                    obj["type"] = JsonValue(static_cast<int>(v->type));
                    obj["linearVelocity"] = vectorToJson(v->linearVelocity);
                    obj["angularVelocity"] = JsonValue(v->angularVelocity);
                    obj["gravityScale"] = JsonValue(v->gravityScale);
                    obj["linearDamping"] = JsonValue(v->linearDamping);
                    obj["angularDamping"] = JsonValue(v->angularDamping);
                    obj["density"] = JsonValue(v->density);
                    obj["friction"] = JsonValue(v->friction);
                    obj["restitution"] = JsonValue(v->restitution);
                    obj["fixedRotation"] = JsonValue(v->fixedRotation);
                    obj["bullet"] = JsonValue(v->bullet);
                    obj["enabled"] = JsonValue(v->enabled);
                    obj["sensor"] = JsonValue(v->sensor);
                    obj["categoryBits"] = JsonValue(v->categoryBits);
                    obj["maskBits"] = JsonValue(v->maskBits);
                    return JsonValue(std::move(obj));
                }
                return std::nullopt;
            },
            [](flecs::entity e, const JsonValue& json) {
                RigidBody2D body;
                body.type = validateRigidBodyType(static_cast<int>(json.at("type").number()));
                body.linearVelocity = jsonToVector(json.at("linearVelocity"));
                body.angularVelocity = finiteFloat(json.at("angularVelocity"));
                body.gravityScale = finiteFloat(json.at("gravityScale"));
                body.linearDamping = finiteFloat(json.at("linearDamping"));
                body.angularDamping = finiteFloat(json.at("angularDamping"));
                body.density = finiteFloat(json.at("density"));
                body.friction = finiteFloat(json.at("friction"));
                body.restitution = finiteFloat(json.at("restitution"));
                body.fixedRotation = json.at("fixedRotation").boolean();
                body.bullet = json.at("bullet").boolean();
                body.enabled = json.at("enabled").boolean();
                body.sensor = json.at("sensor").boolean();
                body.categoryBits = static_cast<std::uint32_t>(json.at("categoryBits").number());
                body.maskBits = static_cast<std::uint32_t>(json.at("maskBits").number());
                e.set<RigidBody2D>(body);
            },
            [](flecs::entity e, BinaryWriter& w) {
                const auto* v = e.get<RigidBody2D>();
                w.writeU8(static_cast<std::uint8_t>(v->type));
                writeVectorBinary(w, v->linearVelocity);
                w.writeF32(v->angularVelocity);
                w.writeF32(v->gravityScale);
                w.writeF32(v->linearDamping);
                w.writeF32(v->angularDamping);
                w.writeF32(v->density);
                w.writeF32(v->friction);
                w.writeF32(v->restitution);
                w.writeBool(v->fixedRotation);
                w.writeBool(v->bullet);
                w.writeBool(v->enabled);
                w.writeBool(v->sensor);
                w.writeU32(v->categoryBits);
                w.writeU32(v->maskBits);
            },
            [](flecs::entity e, BinaryReader& r) {
                RigidBody2D body;
                body.type = validateRigidBodyType(static_cast<int>(r.readU8()));
                body.linearVelocity = readVectorBinary(r);
                body.angularVelocity = finiteBinaryFloat(r);
                body.gravityScale = finiteBinaryFloat(r);
                body.linearDamping = finiteBinaryFloat(r);
                body.angularDamping = finiteBinaryFloat(r);
                body.density = finiteBinaryFloat(r);
                body.friction = finiteBinaryFloat(r);
                body.restitution = finiteBinaryFloat(r);
                body.fixedRotation = r.readBool();
                body.bullet = r.readBool();
                body.enabled = r.readBool();
                body.sensor = r.readBool();
                body.categoryBits = r.readU32();
                body.maskBits = r.readU32();
                e.set<RigidBody2D>(body);
            },
        });

        registry.registerComponent({
            "Camera2D",
            [](flecs::query_builder<>& b) { b.with<Camera2D>(); },
            [](flecs::entity e) { return e.has<Camera2D>(); },
            [](flecs::entity e) -> std::optional<JsonValue> {
                if (const auto* v = e.get<Camera2D>()) {
                    JsonValue::Object obj;
                    obj["zoom"] = JsonValue(v->zoom);
                    obj["active"] = JsonValue(v->active);
                    obj["maxShakeOffset"] = JsonValue(v->maxShakeOffset);
                    obj["maxShakeRotation"] = JsonValue(v->maxShakeRotation);
                    return JsonValue(std::move(obj));
                }
                return std::nullopt;
            },
            [](flecs::entity e, const JsonValue& json) {
                Camera2D camera;
                camera.zoom = finiteFloat(json.at("zoom"));
                camera.active = json.at("active").boolean();
                camera.maxShakeOffset = finiteFloat(json.at("maxShakeOffset"));
                camera.maxShakeRotation = finiteFloat(json.at("maxShakeRotation"));
                // Reset runtime-only shake state on load.
                camera.shakeIntensity = 0.0f;
                camera.shakeDuration = 0.0f;
                camera.shakeRemaining = 0.0f;
                camera.shakeClock = 0.0f;
                camera.shakeOffset = {};
                camera.shakeRotation = 0.0f;
                e.set<Camera2D>(camera);
            },
            [](flecs::entity e, BinaryWriter& w) {
                const auto* v = e.get<Camera2D>();
                w.writeF32(v->zoom);
                w.writeBool(v->active);
                w.writeF32(v->maxShakeOffset);
                w.writeF32(v->maxShakeRotation);
            },
            [](flecs::entity e, BinaryReader& r) {
                Camera2D camera;
                camera.zoom = finiteBinaryFloat(r);
                camera.active = r.readBool();
                camera.maxShakeOffset = finiteBinaryFloat(r);
                camera.maxShakeRotation = finiteBinaryFloat(r);
                e.set<Camera2D>(camera);
            },
        });
    }

    ComponentRegistry& getComponentRegistry(flecs::world& world) {
        auto& registry = world.ensure<ComponentRegistry>();
        if (registry.components().empty()) {
            ComponentRegistry::registerBuiltins(registry);
        }
        return registry;
    }

    const ComponentRegistry* tryGetComponentRegistry(const flecs::world& world) {
        const ecs_entity_t compId = ecs_lookup_path_w_sep(world, 0, "Levi::ComponentRegistry", "::", "::", false);
        if (compId == 0) return nullptr;
        return static_cast<const ComponentRegistry*>(ecs_get_id(world, compId, compId));
    }

    bool isSceneEntity(flecs::entity entity) {
        if (!entity || !entity.is_alive()) return false;
        if (flecs::strip_generation(entity.id()) < EcsFirstUserEntityId) return false;
        const std::string path = entity.path().c_str();
        if (path.rfind("::flecs", 0) == 0) return false;
        if (entity.has(flecs::Module) || entity.has<flecs::Component>() || entity.has(flecs::System)) return false;
        if (entity.has<ScriptComponentSchemaTag>()) return false;

        // Explicit scene ownership overrides all legacy name heuristics so entities
        // named "World", "$foo", or a Lua schema name remain visible and persisted.
        if (entity.has<SceneEntityTag>()) return true;

        // Backwards-compatible fallback for untagged user entities created directly via flecs::world::entity().
        const std::string name = entity.name().c_str();
        if (!name.empty() && (name[0] == '$' || name == "World" || name == "Query" || name == "Observer")) {
            return false;
        }
        if (name.empty() && !entity.parent()) {
            // Unnamed root entities are treated as scene entities only when they carry
            // at least one registered component (filtering out internal Flecs query entities).
            if (const auto* registry = tryGetComponentRegistry(entity.world())) {
                for (const auto& codec : registry->components()) {
                    if (codec.has && codec.has(entity)) return true;
                }
            }
            return entity.has<Position2D>() || entity.has<Scale2D>() || entity.has<Rotation2D>() ||
                   entity.has<Sprite2D>() || entity.has<AABBCollider2D>() || entity.has<CircleCollider2D>() ||
                   entity.has<RigidBody2D>() || entity.has<Camera2D>();
        }
        const auto* scriptRegistry = tryGetScriptComponentRegistry(entity.world());
        return name.empty() || !scriptRegistry || scriptRegistry->getSchema(name) == nullptr;
    }

} // namespace Levi
