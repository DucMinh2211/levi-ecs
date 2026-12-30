#include "Levi/LuaScriptManager.h"
#include "Levi/AssetManager.h"
#include "Levi/Camera2D.h"
#include "Levi/ComponentRegistry.h"
#include "Levi/Components.h"
#include "Levi/Input.h"
#include "Levi/Math.h"
#include "Levi/Physics2D.h"
#include "Levi/SystemManager.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <tuple>

namespace {

    using LuaMutationResult = std::tuple<bool, sol::optional<std::string>>;

    LuaMutationResult luaOk() {
        return {true, sol::nullopt};
    }

    LuaMutationResult luaFail(std::string message) {
        return {false, std::move(message)};
    }

    bool isLiveEntity(flecs::world* world, std::uint64_t id) {
        return world != nullptr && id != 0 && ecs_is_alive(*world, id);
    }

    bool isNativeComponentName(const std::string& name) {
        return name == "Position2D" || name == "Scale2D" || name == "Rotation2D" || name == "Sprite2D" ||
               name == "AABBCollider2D" || name == "CircleCollider2D" || name == "RigidBody2D" || name == "Camera2D" ||
               name == "ScriptComponent" || name == "ScriptComponentSchemaTag";
    }

    bool isValidSchemaName(flecs::world* world, const std::string& name, std::string& error) {
        if (name.empty()) {
            error = "component schema name must not be empty";
            return false;
        }
        if (name[0] == '$' || name.find("::") != std::string::npos || name.find('.') != std::string::npos) {
            error = "invalid component schema name: " + name;
            return false;
        }
        if (name == Levi::kScriptSchemaScopeName || isNativeComponentName(name)) {
            error = "component schema name collides with a built-in engine type: " + name;
            return false;
        }
        if (world) {
            const flecs::entity_t existingRoot = ecs_lookup_child(*world, 0, name.c_str());
            if (existingRoot != 0 && ecs_is_alive(*world, existingRoot)) {
                error = "component schema name collides with an existing entity, module, or system: " + name;
                return false;
            }
        }
        return true;
    }

    struct ScriptEntityOwner {
        std::uint64_t id = 0;
    };

    std::uint64_t nextScriptOwnerId() {
        static std::atomic_uint64_t nextId{1};
        return nextId.fetch_add(1, std::memory_order_relaxed);
    }

    sol::optional<std::uint64_t> tryCreateEntity(flecs::world* world, const sol::optional<std::string>& name) {
        if (!world) return sol::nullopt;
        if (name && !name->empty()) {
            const auto existing = world->lookup(name->c_str());
            if (existing && existing.is_alive()) return sol::nullopt;
            return world->entity(name->c_str()).id();
        }
        return world->entity().id();
    }

    sol::optional<std::uint64_t> findEntity(flecs::world* world, const std::string& name) {
        if (!world || name.empty()) return sol::nullopt;
        const auto entity = world->lookup(name.c_str());
        if (!entity || !entity.is_alive()) return sol::nullopt;
        return entity.id();
    }

    bool isOwnedBy(flecs::entity entity, std::uint64_t ownerId) {
        if (!entity || !entity.is_alive()) return false;
        const auto* owner = entity.get<ScriptEntityOwner>();
        return owner && owner->id == ownerId;
    }

    void destroyOwnedEntities(flecs::world* world, std::uint64_t ownerId) {
        if (!world || !ownerId) return;
        world->component<ScriptEntityOwner>();
        std::vector<flecs::entity_t> entities;
        world->each<ScriptEntityOwner>([&](flecs::entity entity, ScriptEntityOwner& owner) {
            if (owner.id == ownerId) entities.push_back(entity.id());
        });
        for (const auto id : entities) {
            auto entity = world->entity(id);
            if (isOwnedBy(entity, ownerId)) entity.destruct();
        }
    }

    void transferOwnedEntities(flecs::world* world, std::uint64_t fromOwnerId, std::uint64_t toOwnerId) {
        if (!world || !fromOwnerId || !toOwnerId || fromOwnerId == toOwnerId) return;
        world->component<ScriptEntityOwner>();
        world->each<ScriptEntityOwner>([fromOwnerId, toOwnerId](flecs::entity, ScriptEntityOwner& owner) {
            if (owner.id == fromOwnerId) owner.id = toOwnerId;
        });
    }

    bool parseSchemaFromLua(flecs::world* world, const std::string& projectPath, const std::string& name,
                            sol::table defaultValues, Levi::ScriptComponentSchema& outSchema, std::string& outError) {
        if (!isValidSchemaName(world, name, outError)) {
            return false;
        }

        Levi::ScriptComponentSchema schema;
        schema.name = name;

        for (auto& pair : defaultValues) {
            if (pair.first.get_type() != sol::type::string) {
                outError = "component schema field names must be strings";
                return false;
            }
            const std::string fieldName = pair.first.as<std::string>();
            if (fieldName.empty()) {
                outError = "component schema field name must not be empty";
                return false;
            }

            Levi::ScriptFieldType type = Levi::ScriptFieldType::Unknown;
            std::optional<Levi::ScriptValue> fieldDefault;

            sol::object val = pair.second;
            if (val.get_type() == sol::type::boolean) {
                type = Levi::ScriptFieldType::Bool;
                fieldDefault = val.as<bool>();
            } else if (val.get_type() == sol::type::number) {
                sol::stack::push(val.lua_state(), val);
                const bool isInteger = lua_isinteger(val.lua_state(), -1) != 0;
                lua_pop(val.lua_state(), 1);
                if (isInteger) {
                    type = Levi::ScriptFieldType::Int;
                    fieldDefault = val.as<int>();
                } else {
                    type = Levi::ScriptFieldType::Float;
                    fieldDefault = val.as<float>();
                }
            } else if (val.get_type() == sol::type::string) {
                type = Levi::ScriptFieldType::String;
                fieldDefault = val.as<std::string>();
            } else if (val.get_type() == sol::type::table) {
                sol::table t = val.as<sol::table>();
                sol::optional<std::string> tag = t["__type"];
                if (tag && *tag == "AssetPath") {
                    type = Levi::ScriptFieldType::AssetPath;
                    sol::optional<std::string> assetVal = t["value"];
                    fieldDefault = Levi::normalizeProjectAssetPath(assetVal.value_or(std::string{}), projectPath);
                }
            }

            if (type == Levi::ScriptFieldType::Unknown) {
                outError = "unsupported default field type for '" + name + "." + fieldName + "'";
                return false;
            }

            schema.fields.push_back({fieldName, type, std::move(fieldDefault)});
        }

        outSchema = std::move(schema);
        return true;
    }

    void writeTextFileIfChanged(const std::filesystem::path& path, const std::string& content) {
        std::ifstream currentFile(path, std::ios::binary);
        if (currentFile) {
            std::ostringstream current;
            current << currentFile.rdbuf();
            if (current.str() == content) return;
        }

        std::filesystem::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        if (!output) throw std::runtime_error("Cannot write " + path.string());
        output << content;
        if (!output) throw std::runtime_error("Failed while writing " + path.string());
    }

} // namespace

namespace Levi {

    LuaScriptManager::LuaScriptManager() : initialized_(false), world_(nullptr) {
        std::cout << "[LuaScriptManager] Constructed." << std::endl;
    }

    LuaScriptManager::~LuaScriptManager() {
        shutdown();
    }

    bool LuaScriptManager::init(const std::string& projectPath, flecs::world* world) {
        if (initialized_) {
            shutdown();
        }

        projectPath_ = std::filesystem::path(projectPath).lexically_normal().string();
        scriptsFolder_ = (std::filesystem::path(projectPath_) / "scripts").string();
        world_ = world;

        if (!world_) return false;

        try {
            lua_ = sol::state();
            lua_.open_libraries(sol::lib::base, sol::lib::package, sol::lib::math, sol::lib::string, sol::lib::table);

            // Resolve modules relative to both the project root and scripts folder.
            std::string path = lua_["package"]["path"];
            const std::string projectLuaPath = std::filesystem::path(projectPath_).generic_string();
            const std::string scriptsLuaPath = std::filesystem::path(scriptsFolder_).generic_string();
            path += ";" + projectLuaPath + "/?.lua";
            path += ";" + projectLuaPath + "/?/init.lua";
            path += ";" + scriptsLuaPath + "/?.lua";
            path += ";" + scriptsLuaPath + "/?/init.lua";
            lua_["package"]["path"] = path;

            bindECS(world_);
            exportAPIDefinitions();

            initialized_ = true;
            std::cout << "[LuaScriptManager] Lua VM initialized for project: " << projectPath << std::endl;

            return loadAllScripts();
        } catch (const std::exception& e) {
            std::cerr << "[LuaScriptManager] Init Error: " << e.what() << std::endl;
            return false;
        }
    }

    void LuaScriptManager::bindECS(flecs::world* world) {
        if (!world) return;

        // Pre-register world-scoped metadata components so read-only queries and
        // teardown paths never hit Flecs COMPONENT_NOT_REGISTERED on fresh worlds.
        world->component<ScriptEntityOwner>();
        world->component<SceneEntityTag>();
        world->component<ScriptComponentSchemaTag>();
        (void)Levi::getComponentRegistry(*world);
        (void)Levi::getScriptComponentRegistry(*world);

        // Register enums
        lua_.new_enum("PivotType", "Percent", PivotType::Percent, "Pixel", PivotType::Pixel);
        lua_.new_enum("RigidBodyType2D", "Static", RigidBodyType2D::Static, "Kinematic", RigidBodyType2D::Kinematic,
                      "Dynamic", RigidBodyType2D::Dynamic);

        // Register types for Lua
        lua_.new_usertype<Position2D>("Position2D", "x", &Position2D::x, "y", &Position2D::y);
        lua_.new_usertype<Scale2D>("Scale2D", "x", &Scale2D::x, "y", &Scale2D::y);
        lua_.new_usertype<Rotation2D>("Rotation2D", "angle", &Rotation2D::angle, "pivot", &Rotation2D::pivot,
                                      "pivotType", &Rotation2D::pivotType);
        lua_.new_usertype<Vector2>("Vector2", "x", &Vector2::x, "y", &Vector2::y);
        lua_.new_usertype<Sprite2D>("Sprite2D", "texturePath", &Sprite2D::texturePath, "size", &Sprite2D::size);
        lua_.new_usertype<AABBCollider2D>("AABBCollider2D", "size", &AABBCollider2D::size, "offset",
                                          &AABBCollider2D::offset);
        lua_.new_usertype<CircleCollider2D>("CircleCollider2D", "radius", &CircleCollider2D::radius, "offset",
                                            &CircleCollider2D::offset);
        lua_.new_usertype<RigidBody2D>(
            "RigidBody2D", "type", &RigidBody2D::type, "linearVelocity", &RigidBody2D::linearVelocity,
            "angularVelocity", &RigidBody2D::angularVelocity, "gravityScale", &RigidBody2D::gravityScale,
            "linearDamping", &RigidBody2D::linearDamping, "angularDamping", &RigidBody2D::angularDamping, "density",
            &RigidBody2D::density, "friction", &RigidBody2D::friction, "restitution", &RigidBody2D::restitution,
            "fixedRotation", &RigidBody2D::fixedRotation, "bullet", &RigidBody2D::bullet, "enabled",
            &RigidBody2D::enabled, "sensor", &RigidBody2D::sensor, "categoryBits", &RigidBody2D::categoryBits,
            "maskBits", &RigidBody2D::maskBits);
        lua_.new_usertype<Camera2D>("Camera2D", "zoom", &Camera2D::zoom, "active", &Camera2D::active, "maxShakeOffset",
                                    &Camera2D::maxShakeOffset, "maxShakeRotation", &Camera2D::maxShakeRotation);

        auto ecs = lua_.create_table();

        // --- CORE API ---

        // Entity mutation requires a script owner. loadScript replaces these
        // placeholders in each isolated environment.
        ecs["createEntity"] = [](sol::optional<std::string>) -> sol::optional<std::uint64_t> { return sol::nullopt; };

        ecs["findEntity"] = [world](const std::string& name) { return findEntity(world, name); };

        // Deletion requires the script-specific table installed by loadScript.
        // The global table is inherited by modules but has no owner identity.
        ecs["deleteEntity"] = [](uint64_t) { return false; };

        // --- Component Management ---

        // Position
        ecs["addPosition"] = [world](uint64_t id, float x, float y) -> LuaMutationResult {
            if (!isLiveEntity(world, id)) return luaFail("entity is not alive");
            world->entity(id).set<Position2D>({x, y});
            return luaOk();
        };
        ecs["setPosition"] = [world](uint64_t id, float x, float y) -> LuaMutationResult {
            if (!isLiveEntity(world, id)) return luaFail("entity is not alive");
            world->entity(id).set<Position2D>({x, y});
            return luaOk();
        };
        ecs["getPosition"] = [world](uint64_t id) -> sol::optional<Position2D> {
            if (!isLiveEntity(world, id)) return sol::nullopt;
            auto e = world->entity(id);
            if (e.has<Position2D>()) return *e.get<Position2D>();
            return sol::nullopt;
        };

        // Scale
        ecs["addScale"] = [world](uint64_t id, float x, float y) -> LuaMutationResult {
            if (!isLiveEntity(world, id)) return luaFail("entity is not alive");
            world->entity(id).set<Scale2D>({x, y});
            return luaOk();
        };
        ecs["setScale"] = [world](uint64_t id, float x, float y) -> LuaMutationResult {
            if (!isLiveEntity(world, id)) return luaFail("entity is not alive");
            world->entity(id).set<Scale2D>({x, y});
            return luaOk();
        };
        ecs["getScale"] = [world](uint64_t id) -> sol::optional<Scale2D> {
            if (!isLiveEntity(world, id)) return sol::nullopt;
            auto e = world->entity(id);
            if (e.has<Scale2D>()) return *e.get<Scale2D>();
            return sol::nullopt;
        };

        // Rotation
        ecs["addRotation"] = [world](uint64_t id, float angle) -> LuaMutationResult {
            if (!isLiveEntity(world, id)) return luaFail("entity is not alive");
            world->entity(id).set<Rotation2D>({angle});
            return luaOk();
        };
        ecs["setRotation"] = [world](uint64_t id, float angle) -> LuaMutationResult {
            if (!isLiveEntity(world, id)) return luaFail("entity is not alive");
            auto e = world->entity(id);
            if (auto rot = e.get_mut<Rotation2D>()) {
                rot->angle = angle;
            } else {
                e.set<Rotation2D>({angle});
            }
            return luaOk();
        };
        ecs["setRotationPivot"] = [world](uint64_t id, float x, float y, PivotType type) -> LuaMutationResult {
            if (!isLiveEntity(world, id)) return luaFail("entity is not alive");
            auto e = world->entity(id);
            auto* rot = e.get_mut<Rotation2D>();
            if (!rot) return luaFail("entity does not have Rotation2D");
            rot->pivot = {x, y};
            rot->pivotType = type;
            return luaOk();
        };
        ecs["getRotation"] = [world](uint64_t id) -> sol::optional<Rotation2D> {
            if (!isLiveEntity(world, id)) return sol::nullopt;
            auto e = world->entity(id);
            if (e.has<Rotation2D>()) return *e.get<Rotation2D>();
            return sol::nullopt;
        };

        // Sprite
        ecs["addSprite"] = [this, world](uint64_t id, const std::string& path, float w, float h) -> LuaMutationResult {
            if (!isLiveEntity(world, id)) return luaFail("entity is not alive");
            const std::string normalizedPath = normalizeProjectAssetPath(path, this->projectPath_);
            world->entity(id).set<Sprite2D>({normalizedPath, {w, h}});
            return luaOk();
        };
        ecs["getSprite"] = [world](uint64_t id) -> sol::optional<Sprite2D> {
            if (!isLiveEntity(world, id)) return sol::nullopt;
            auto e = world->entity(id);
            if (e.has<Sprite2D>()) return *e.get<Sprite2D>();
            return sol::nullopt;
        };

        ecs["addAABBCollider"] = [world](uint64_t id, float width, float height) -> LuaMutationResult {
            if (!isLiveEntity(world, id)) return luaFail("entity is not alive");
            world->entity(id).set<AABBCollider2D>({{width, height}, {0.0f, 0.0f}});
            return luaOk();
        };
        ecs["addCircleCollider"] = [world](uint64_t id, float radius) -> LuaMutationResult {
            if (!isLiveEntity(world, id)) return luaFail("entity is not alive");
            world->entity(id).set<CircleCollider2D>({radius, {0.0f, 0.0f}});
            return luaOk();
        };
        ecs["addRigidBody"] = [world](uint64_t id, sol::optional<RigidBodyType2D> type) -> LuaMutationResult {
            if (!isLiveEntity(world, id)) return luaFail("entity is not alive");
            auto entity = world->entity(id);
            if (!entity.has<Position2D>()) entity.set<Position2D>({0.0f, 0.0f});
            RigidBody2D body;
            body.type = type.value_or(RigidBodyType2D::Dynamic);
            entity.set<RigidBody2D>(body);
            return luaOk();
        };
        ecs["getRigidBody"] = [world](uint64_t id) -> sol::optional<RigidBody2D> {
            if (!isLiveEntity(world, id)) return sol::nullopt;
            auto e = world->entity(id);
            if (e.has<RigidBody2D>()) return *e.get<RigidBody2D>();
            return sol::nullopt;
        };
        ecs["addCamera"] = [world](uint64_t id, sol::optional<float> zoom) -> LuaMutationResult {
            if (!isLiveEntity(world, id)) return luaFail("entity is not alive");
            auto entity = world->entity(id);
            if (!entity.has<Position2D>()) entity.set<Position2D>({0.0f, 0.0f});
            Camera2D camera;
            camera.zoom = Camera2DSystem::clampZoom(zoom.value_or(1.0f));
            entity.set<Camera2D>(camera);
            return luaOk();
        };
        ecs["getCamera"] = [world](uint64_t id) -> sol::optional<Camera2D> {
            if (!isLiveEntity(world, id)) return sol::nullopt;
            auto e = world->entity(id);
            if (e.has<Camera2D>()) return *e.get<Camera2D>();
            return sol::nullopt;
        };

        // --- Dynamic Script Components (ECS Abstraction Phase 1) ---

        ecs["AssetPath"] = [this](std::string path) -> sol::table {
            sol::table t = lua_.create_table();
            t["__type"] = "AssetPath";
            t["value"] = normalizeProjectAssetPath(path, this->projectPath_);
            return t;
        };

        ecs["defineComponent"] = [this, world](std::string name, sol::table defaultValues) -> LuaMutationResult {
            ScriptComponentSchema schema;
            std::string error;
            if (!parseSchemaFromLua(world, this->projectPath_, name, defaultValues, schema, error)) {
                std::cerr << "[Lua] Error defining component '" << name << "': " << error << std::endl;
                return luaFail(error);
            }

            Levi::getScriptComponentRegistry(*world).registerSchema(schema);
            ensureScriptSchemaEntity(*world, name);
            migrateScriptComponents(*world, schema);
            std::cout << "[Lua] Defined Component: " << name << " with " << schema.fields.size() << " fields."
                      << std::endl;
            return luaOk();
        };

        ecs["addComponent"] = [world](uint64_t id, std::string schemaName) -> LuaMutationResult {
            if (!isLiveEntity(world, id)) return luaFail("entity is not alive");

            const auto* schema = Levi::getScriptComponentRegistry(*world).getSchema(schemaName);
            if (!schema) {
                std::cerr << "[Lua] Error: Component schema not found: " << schemaName << std::endl;
                return luaFail("component schema not found: " + schemaName);
            }

            ScriptComponent comp = makeDefaultScriptComponent(*schema);
            world->entity(id).set<ScriptComponent>(ensureScriptSchemaEntity(*world, schemaName), comp);
            return luaOk();
        };

        ecs["setComponentValue"] = [this, world](uint64_t id, std::string schemaName, std::string fieldName,
                                                 sol::object value) -> LuaMutationResult {
            if (!isLiveEntity(world, id)) return luaFail("entity is not alive");

            const auto* schema = Levi::getScriptComponentRegistry(*world).getSchema(schemaName);
            if (!schema) return luaFail("component schema not found: " + schemaName);

            const ScriptField* declaredField = nullptr;
            for (const auto& field : schema->fields) {
                if (field.name == fieldName) {
                    declaredField = &field;
                    break;
                }
            }
            if (!declaredField) {
                return luaFail("field '" + fieldName + "' is not declared on schema '" + schemaName + "'");
            }

            auto schemaEntity = findScriptSchemaEntity(*world, schemaName);
            if (!schemaEntity) return luaFail("component schema entity not found: " + schemaName);

            auto e = world->entity(id);
            auto* comp = e.get_mut<ScriptComponent>(schemaEntity);
            if (!comp) return luaFail("entity does not have component: " + schemaName);

            switch (declaredField->type) {
            case ScriptFieldType::Bool:
                if (value.get_type() != sol::type::boolean) {
                    return luaFail("field '" + schemaName + "." + fieldName + "' expects a boolean");
                }
                comp->values[fieldName] = value.as<bool>();
                return luaOk();
            case ScriptFieldType::Int: {
                if (value.get_type() != sol::type::number) {
                    return luaFail("field '" + schemaName + "." + fieldName + "' expects an integer");
                }
                sol::stack::push(value.lua_state(), value);
                const bool isInteger = lua_isinteger(value.lua_state(), -1) != 0;
                lua_pop(value.lua_state(), 1);
                if (!isInteger) {
                    const double num = value.as<double>();
                    if (!std::isfinite(num) || std::floor(num) != num ||
                        num < static_cast<double>(std::numeric_limits<int>::min()) ||
                        num > static_cast<double>(std::numeric_limits<int>::max())) {
                        return luaFail("field '" + schemaName + "." + fieldName + "' expects an integer");
                    }
                    comp->values[fieldName] = static_cast<int>(num);
                } else {
                    comp->values[fieldName] = value.as<int>();
                }
                return luaOk();
            }
            case ScriptFieldType::Float: {
                if (value.get_type() != sol::type::number) {
                    return luaFail("field '" + schemaName + "." + fieldName + "' expects a number");
                }
                const float num = value.as<float>();
                if (!std::isfinite(num)) {
                    return luaFail("field '" + schemaName + "." + fieldName + "' expects a finite number");
                }
                comp->values[fieldName] = num;
                return luaOk();
            }
            case ScriptFieldType::String:
                if (value.get_type() != sol::type::string) {
                    return luaFail("field '" + schemaName + "." + fieldName + "' expects a string");
                }
                comp->values[fieldName] = value.as<std::string>();
                return luaOk();
            case ScriptFieldType::AssetPath:
                if (value.get_type() == sol::type::string) {
                    comp->values[fieldName] = normalizeProjectAssetPath(value.as<std::string>(), this->projectPath_);
                    return luaOk();
                }
                if (value.get_type() == sol::type::table) {
                    sol::table t = value.as<sol::table>();
                    sol::optional<std::string> tag = t["__type"];
                    if (tag && *tag == "AssetPath") {
                        sol::optional<std::string> assetVal = t["value"];
                        comp->values[fieldName] =
                            normalizeProjectAssetPath(assetVal.value_or(std::string{}), this->projectPath_);
                        return luaOk();
                    }
                }
                return luaFail("field '" + schemaName + "." + fieldName + "' expects an AssetPath or string");
            case ScriptFieldType::Unknown:
                return luaFail("field '" + schemaName + "." + fieldName + "' has unknown type");
            }
            return luaFail("unsupported field type");
        };

        ecs["getComponentValue"] = [world](uint64_t id, std::string schemaName, std::string fieldName,
                                           sol::this_state L) -> sol::object {
            if (!isLiveEntity(world, id)) return sol::nil;

            auto schemaEntity = findScriptSchemaEntity(*world, schemaName);
            if (!schemaEntity) return sol::nil;

            const auto* comp = world->entity(id).get<ScriptComponent>(schemaEntity);
            if (!comp) return sol::nil;

            auto it = comp->values.find(fieldName);
            if (it == comp->values.end()) return sol::nil;

            return std::visit([L](auto&& arg) -> sol::object { return sol::make_object(L, arg); }, it->second);
        };

        // --- System Management (ECS Abstraction Phase 2) ---

        ecs["registerSystem"] = [this, world](std::string name, sol::table query,
                                              sol::protected_function callback) -> LuaMutationResult {
            if (name.empty()) return luaFail("system name must not be empty");
            if (!callback.valid()) return luaFail("system callback must be a valid function");

            const auto& registry = Levi::getScriptComponentRegistry(*world);
            std::vector<std::string> queryComponents;
            for (auto& pair : query) {
                if (pair.second.get_type() != sol::type::string) {
                    return luaFail("system query component names must be strings");
                }
                const std::string compName = pair.second.as<std::string>();
                const bool isKnownNative = isNativeComponentName(compName) && compName != "ScriptComponent" &&
                                           compName != "ScriptComponentSchemaTag";
                const bool isKnownSchema = registry.getSchema(compName) != nullptr;
                if (!isKnownNative && !isKnownSchema) {
                    std::cerr << "[Lua] Error registering system '" << name
                              << "': unknown component in query: " << compName << std::endl;
                    return luaFail("unknown component in system query: " + compName);
                }
                queryComponents.push_back(compName);
            }
            if (queryComponents.empty()) return luaFail("system query must list at least one component");

            if (!this->systemManager_.registerSystem(name, queryComponents, callback, 0)) {
                return luaFail("system name already registered by another script: " + name);
            }
            std::cout << "[Lua] Registered System: " << name << std::endl;
            return luaOk();
        };

        lua_["ECS"] = ecs;

        auto input = lua_.create_table();
        input["isKeyDown"] = [](const std::string& key) { return Input::instance().isKeyDown(key); };
        input["isKeyPressed"] = [](const std::string& key) { return Input::instance().isKeyPressed(key); };
        input["isKeyReleased"] = [](const std::string& key) { return Input::instance().isKeyReleased(key); };
        input["isMouseButtonDown"] = [](int button) { return Input::instance().isMouseButtonDown(button); };
        input["isMouseButtonPressed"] = [](int button) { return Input::instance().isMouseButtonPressed(button); };
        input["getMousePosition"] = [this]() {
            sol::table result = lua_.create_table();
            result["x"] = Input::instance().mouseX();
            result["y"] = Input::instance().mouseY();
            return result;
        };
        lua_["Input"] = input;

        auto physics = lua_.create_table();
        physics["overlaps"] = [world](uint64_t first, uint64_t second) {
            return Physics2D::overlaps(world->entity(first), world->entity(second));
        };
        physics["overlapsAABB"] = &Physics2D::overlapsAABB;
        physics["overlapsCircle"] = &Physics2D::overlapsCircle;
        physics["setGravity"] = [world](float x, float y) { Physics2D::setGravity(*world, x, y); };
        physics["getGravity"] = [world]() { return Physics2D::getGravity(*world); };
        physics["setLinearVelocity"] = [world](uint64_t id, float x, float y) {
            return Physics2D::setLinearVelocity(*world, id, x, y);
        };
        physics["getLinearVelocity"] = [world](uint64_t id) { return Physics2D::getLinearVelocity(*world, id); };
        physics["applyForce"] = [world](uint64_t id, float x, float y) {
            return Physics2D::applyForce(*world, id, x, y);
        };
        physics["applyImpulse"] = [world](uint64_t id, float x, float y) {
            return Physics2D::applyImpulse(*world, id, x, y);
        };
        physics["isTouching"] = [world](uint64_t first, uint64_t second) {
            return Physics2D::isTouching(*world, first, second);
        };
        physics["beganContact"] = [world](uint64_t first, uint64_t second) {
            return Physics2D::beganContact(*world, first, second);
        };
        physics["endedContact"] = [world](uint64_t first, uint64_t second) {
            return Physics2D::endedContact(*world, first, second);
        };
        lua_["Physics"] = physics;

        auto cameraApi = lua_.create_table();
        cameraApi["getActive"] = [world]() -> sol::optional<uint64_t> {
            auto entity = Camera2DSystem::findActive(*world);
            return entity ? sol::optional<uint64_t>(entity.id()) : sol::nullopt;
        };
        cameraApi["setActive"] = [world](uint64_t id) {
            auto entity = world->entity(id);
            if (!entity.is_alive() || !entity.has<Camera2D>() || !entity.has<Position2D>()) return false;
            Camera2DSystem::setActive(*world, id);
            return true;
        };
        cameraApi["move"] = [world](float x, float y) { return Camera2DSystem::move(*world, x, y); };
        cameraApi["setPosition"] = [world](float x, float y) { return Camera2DSystem::setPosition(*world, x, y); };
        cameraApi["setZoom"] = [world](float zoom) { return Camera2DSystem::setZoom(*world, zoom); };
        cameraApi["getZoom"] = [world]() { return Camera2DSystem::getZoom(*world); };
        cameraApi["shake"] = [world](float intensity, float duration) {
            return Camera2DSystem::shake(*world, intensity, duration);
        };
        lua_["Camera"] = cameraApi;

        auto scene = lua_.create_table();
        scene["load"] = [this](const std::string& path) {
            if (!runtimeActive_ || path.empty()) return false;
            pendingScenePath_ = path;
            return true;
        };
        scene["reload"] = [this]() {
            if (!runtimeActive_ || currentScenePath_.empty()) return false;
            pendingScenePath_ = currentScenePath_;
            return true;
        };
        scene["current"] = [this]() { return currentScenePath_; };
        lua_["Scene"] = scene;
    }

    void LuaScriptManager::shutdown() {
        if (!initialized_) return;

        std::cout << "[LuaScriptManager] Shutting down Lua VM..." << std::endl;

        if (runtimeActive_) stopRuntime();

        // Lua systems keep protected_function references into this VM. Release
        // them before any script environments or the Lua state are destroyed.
        systemManager_.clear();

        // Clean up entities created at script top-level as well. Runtime
        // entities have already been removed by stopRuntime().
        for (const auto& script : scripts_) destroyOwnedEntities(world_, script->ownerId);

        // Release all Lua references before resetting the Lua state.
        for (auto& s : scripts_) {
            s->onInit = sol::nil;
            s->onUpdate = sol::nil;
            s->onShutdown = sol::nil;
            s->env = sol::environment();
        }
        scripts_.clear();

        lua_["ECS"] = sol::nil;
        lua_["Input"] = sol::nil;
        lua_["Physics"] = sol::nil;
        lua_["Camera"] = sol::nil;
        lua_["Scene"] = sol::nil;
        lua_["entities"] = sol::nil;

        // Destroy and reinitialize the Lua VM.
        try {
            lua_.collect_garbage();
            lua_ = sol::state();
        } catch (...) {
        }

        if (world_) {
            Levi::getScriptComponentRegistry(*world_).clear();
            Levi::clearScriptSchemaEntities(*world_);
        }
        world_ = nullptr;
        initialized_ = false;
        runtimeActive_ = false;
        pendingScenePath_.reset();
        currentScenePath_.clear();
        std::cout << "[LuaScriptManager] Shutdown successful." << std::endl;
    }

    void LuaScriptManager::unloadScript(ScriptInfo& info) {
        if (runtimeActive_ && info.loaded && info.onShutdown.valid()) {
            auto result = info.onShutdown();
            if (!result.valid()) {
                sol::error err = result;
                std::cerr << "[Lua] Error in onShutdown while unloading " << info.path << ": " << err.what()
                          << std::endl;
            }
        }

        destroyOwnedEntities(world_, info.ownerId);
        systemManager_.removeSystemsByOwner(info.ownerId);
        info.onInit = sol::nil;
        info.onUpdate = sol::nil;
        info.onShutdown = sol::nil;
        info.env = sol::environment();
        info.callbackErrorCounts.clear();
        info.quarantinedCallbacks.clear();
        info.loaded = false;
    }

    bool LuaScriptManager::loadScript(const std::string& scriptPath) {
        ScriptInfo* info = nullptr;
        for (auto& sPtr : scripts_) {
            if (sPtr->path == scriptPath) {
                info = sPtr.get();
                break;
            }
        }
        if (!info || !world_) return false;

        // Stage execution in a fresh environment so syntax/runtime load errors
        // never corrupt the currently active script, entities, systems, or schemas.
        sol::environment stagingEnv(lua_, sol::create, lua_.globals());
        sol::table scriptEcs = lua_.create_table();
        sol::table globalEcs = lua_["ECS"];
        for (auto& pair : globalEcs) {
            scriptEcs[pair.first] = pair.second;
        }

        const std::uint64_t stagingOwnerId = nextScriptOwnerId();
        auto activeOwnerId = std::make_shared<std::uint64_t>(stagingOwnerId);
        auto committed = std::make_shared<bool>(false);
        auto stagedSchemas = std::make_shared<std::vector<ScriptComponentSchema>>();
        auto stagedSystems = std::make_shared<std::vector<LuaSystem>>();

        scriptEcs["createEntity"] = [this,
                                     activeOwnerId](sol::optional<std::string> name) -> sol::optional<std::uint64_t> {
            auto id = tryCreateEntity(this->world_, name);
            if (!id) return sol::nullopt;
            this->world_->entity(*id).set<ScriptEntityOwner>({*activeOwnerId});
            return id;
        };
        scriptEcs["deleteEntity"] = [this, activeOwnerId](std::uint64_t id) {
            if (!this->world_) return false;
            auto entity = this->world_->entity(id);
            if (!isOwnedBy(entity, *activeOwnerId)) return false;
            entity.destruct();
            return true;
        };
        scriptEcs["defineComponent"] = [this, committed, stagedSchemas](std::string name,
                                                                        sol::table defaultValues) -> LuaMutationResult {
            ScriptComponentSchema schema;
            std::string error;
            if (!parseSchemaFromLua(this->world_, this->projectPath_, name, defaultValues, schema, error)) {
                std::cerr << "[Lua] Error defining component '" << name << "': " << error << std::endl;
                return luaFail(error);
            }

            if (!*committed) {
                auto it = std::find_if(stagedSchemas->begin(), stagedSchemas->end(),
                                       [&name](const ScriptComponentSchema& s) { return s.name == name; });
                if (it != stagedSchemas->end()) {
                    *it = std::move(schema);
                } else {
                    stagedSchemas->push_back(std::move(schema));
                }
                return luaOk();
            }

            Levi::getScriptComponentRegistry(*this->world_).registerSchema(schema);
            ensureScriptSchemaEntity(*this->world_, name);
            migrateScriptComponents(*this->world_, schema);
            return luaOk();
        };
        scriptEcs["registerSystem"] = [this, info, committed, stagedSchemas,
                                       stagedSystems](std::string name, sol::table query,
                                                      sol::protected_function callback) -> LuaMutationResult {
            if (name.empty()) return luaFail("system name must not be empty");
            if (!callback.valid()) return luaFail("system callback must be a valid function");

            if (this->systemManager_.hasSystemOwnedByOther(name, info->ownerId)) {
                std::cerr << "[Lua] Error registering system '" << name << "': already owned by another script"
                          << std::endl;
                return luaFail("system name already registered by another script: " + name);
            }

            const auto& registry = Levi::getScriptComponentRegistry(*this->world_);
            std::vector<std::string> queryComponents;
            for (auto& pair : query) {
                if (pair.second.get_type() != sol::type::string) {
                    return luaFail("system query component names must be strings");
                }
                const std::string compName = pair.second.as<std::string>();
                const bool isKnownNative = isNativeComponentName(compName) && compName != "ScriptComponent" &&
                                           compName != "ScriptComponentSchemaTag";
                const bool isKnownRegistered = registry.getSchema(compName) != nullptr;
                const bool isKnownStaged =
                    std::any_of(stagedSchemas->begin(), stagedSchemas->end(),
                                [&compName](const ScriptComponentSchema& s) { return s.name == compName; });
                if (!isKnownNative && !isKnownRegistered && !isKnownStaged) {
                    std::cerr << "[Lua] Error registering system '" << name
                              << "': unknown component in query: " << compName << std::endl;
                    return luaFail("unknown component in system query: " + compName);
                }
                queryComponents.push_back(compName);
            }
            if (queryComponents.empty()) return luaFail("system query must list at least one component");

            if (!*committed) {
                auto it = std::find_if(stagedSystems->begin(), stagedSystems->end(),
                                       [&name](const LuaSystem& s) { return s.name == name; });
                if (it != stagedSystems->end()) {
                    it->queryComponents = std::move(queryComponents);
                    it->callback = std::move(callback);
                } else {
                    LuaSystem sys;
                    sys.name = name;
                    sys.queryComponents = std::move(queryComponents);
                    sys.callback = std::move(callback);
                    sys.ownerId = info->ownerId;
                    stagedSystems->push_back(std::move(sys));
                }
                return luaOk();
            }

            if (!this->systemManager_.registerSystem(name, queryComponents, std::move(callback), info->ownerId)) {
                return luaFail("system name already registered by another script: " + name);
            }
            return luaOk();
        };

        stagingEnv["ECS"] = scriptEcs;
        // Keep _G inside the isolated environment so scripts cannot bypass
        // ownership checks through the process-global ECS table.
        stagingEnv["_G"] = stagingEnv;

        auto result = lua_.safe_script_file(scriptPath, stagingEnv, sol::script_pass_on_error);
        if (!result.valid()) {
            sol::error err = result;
            destroyOwnedEntities(world_, stagingOwnerId);
            info->errorMessage = err.what();
            lastError_ = err.what();
            std::cerr << "[Lua] Error loading " << scriptPath << ": " << err.what() << std::endl;
            return false;
        }

        // Staging succeeded: shut down previous version (if any), commit schemas,
        // migrate existing ScriptComponent instances, and swap systems & callbacks.
        if (info->loaded) {
            if (runtimeActive_ && info->onShutdown.valid()) {
                auto shutdownRes = info->onShutdown();
                if (!shutdownRes.valid()) {
                    sol::error err = shutdownRes;
                    std::cerr << "[Lua] Error in onShutdown before reload: " << err.what() << std::endl;
                }
            }
            destroyOwnedEntities(world_, info->ownerId);
        }

        transferOwnedEntities(world_, stagingOwnerId, info->ownerId);
        *activeOwnerId = info->ownerId;
        *committed = true;

        auto& registry = Levi::getScriptComponentRegistry(*world_);
        for (const auto& schema : *stagedSchemas) {
            registry.registerSchema(schema);
            ensureScriptSchemaEntity(*world_, schema.name);
            migrateScriptComponents(*world_, schema);
            std::cout << "[Lua] Defined Component: " << schema.name << " with " << schema.fields.size() << " fields."
                      << std::endl;
        }

        systemManager_.replaceSystemsForOwner(info->ownerId, std::move(*stagedSystems));
        for (const auto& sys : systemManager_.getSystems()) {
            if (sys.ownerId == info->ownerId) {
                std::cout << "[Lua] Registered System: " << sys.name << std::endl;
            }
        }

        info->env = std::move(stagingEnv);
        info->onInit = info->env["onInit"];
        info->onUpdate = info->env["onUpdate"];
        info->onShutdown = info->env["onShutdown"];
        info->callbackErrorCounts.clear();
        info->quarantinedCallbacks.clear();
        info->errorMessage.clear();
        info->loaded = true;
        std::cout << "[LuaScriptManager] Loaded: " << scriptPath << std::endl;
        return true;
    }

    bool LuaScriptManager::reloadScript(const std::string& scriptPath) {
        ScriptInfo* info = nullptr;
        for (auto& sPtr : scripts_) {
            if (sPtr->path == scriptPath) {
                info = sPtr.get();
                break;
            }
        }
        if (!info) return false;

        std::cout << "[LuaScriptManager] Reloading: " << scriptPath << std::endl;

        if (loadScript(scriptPath)) {
            if (runtimeActive_ && info->onInit.valid()) {
                auto res = info->onInit();
                if (!res.valid()) {
                    sol::error err = res;
                    std::cerr << "[Lua] Error in onInit after reload: " << err.what() << std::endl;
                }
            }
            return true;
        }
        return false;
    }

    std::vector<std::pair<std::string, std::filesystem::file_time_type>> LuaScriptManager::discoverScriptFiles() const {
        std::vector<std::pair<std::string, std::filesystem::file_time_type>> discovered;
        std::error_code ec;
        if (scriptsFolder_.empty() || !std::filesystem::exists(scriptsFolder_, ec) || ec) return discovered;

        for (const auto& entry : std::filesystem::recursive_directory_iterator(scriptsFolder_, ec)) {
            if (ec) break;
            if (entry.is_regular_file(ec) && !ec && entry.path().extension() == ".lua") {
                std::string pathStr = entry.path().lexically_normal().string();

                // Skip internal engine API and editor configs
                if (pathStr.find("levi-api") != std::string::npos) continue;
                if (pathStr.find("editor-configs") != std::string::npos) continue;
                if (pathStr.find(".git") != std::string::npos) continue;

                const auto mtime = std::filesystem::last_write_time(entry.path(), ec);
                if (!ec) discovered.emplace_back(std::move(pathStr), mtime);
            }
        }

        std::sort(discovered.begin(), discovered.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        return discovered;
    }

    void LuaScriptManager::scanScriptsFolder() {
        scripts_.clear();
        for (const auto& [pathStr, mtime] : discoverScriptFiles()) {
            auto info = std::make_unique<ScriptInfo>();
            info->path = pathStr;
            info->lastModified = mtime;
            info->loaded = false;
            info->ownerId = nextScriptOwnerId();
            scripts_.push_back(std::move(info));
        }
    }

    bool LuaScriptManager::loadAllScripts() {
        if (!initialized_) return false;
        lastError_.clear();
        scanScriptsFolder();
        bool allLoaded = true;
        for (auto& s : scripts_) {
            if (!loadScript(s->path)) allLoaded = false;
        }
        return allLoaded;
    }

    void LuaScriptManager::executeSystems() {
        if (!initialized_ || !world_) return;

        const auto& componentRegistry = Levi::getComponentRegistry(*world_);
        for (auto& sys : systemManager_.getSystems()) {
            if (!sys.isEnabled || sys.quarantined) continue;

            auto builder = world_->query_builder();
            bool validQuery = true;
            for (const auto& compName : sys.queryComponents) {
                if (const auto* nativeCodec = componentRegistry.findComponent(compName);
                    nativeCodec && nativeCodec->addToQuery) {
                    nativeCodec->addToQuery(builder);
                } else {
                    auto schemaEntity = findScriptSchemaEntity(*world_, compName);
                    if (!schemaEntity) {
                        validQuery = false;
                        break;
                    }
                    builder.with<ScriptComponent>(schemaEntity);
                }
            }
            if (!validQuery) continue;

            auto q = builder.build();
            q.each([&](flecs::entity e) {
                if (sys.quarantined) return;
                auto result = sys.callback(e.id());
                if (!result.valid()) {
                    sol::error err = result;
                    ++sys.consecutiveErrors;
                    lastError_ = err.what();
                    std::cerr << "[Lua System Error] " << sys.name << ": " << err.what() << std::endl;
                    if (sys.consecutiveErrors >= SystemManager::MaxConsecutiveErrors) {
                        sys.quarantined = true;
                        std::cerr << "[Lua] Quarantined repeatedly failing system '" << sys.name << "' until reload."
                                  << std::endl;
                    }
                } else {
                    sys.consecutiveErrors = 0;
                }
            });
        }
    }

    void LuaScriptManager::startRuntime() {
        if (!initialized_ || runtimeActive_) return;

        const bool deferred = world_ && world_->is_deferred();
        if (deferred) world_->defer_suspend();

        pendingScenePath_.reset();
        runtimeActive_ = true;
        callFunction("onInit");
        callFunction("onPlay");

        if (deferred) world_->defer_resume();
    }

    void LuaScriptManager::stopRuntime() {
        if (!initialized_ || !runtimeActive_) return;

        const bool deferred = world_ && world_->is_deferred();
        if (deferred) world_->defer_suspend();

        callFunction("onStop");
        callFunction("onShutdown");
        for (const auto& script : scripts_) destroyOwnedEntities(world_, script->ownerId);
        runtimeActive_ = false;
        pendingScenePath_.reset();

        if (deferred) world_->defer_resume();
    }

    std::optional<std::string> LuaScriptManager::takePendingSceneLoad() {
        auto request = std::move(pendingScenePath_);
        pendingScenePath_.reset();
        return request;
    }

    void LuaScriptManager::checkForChanges() {
        if (!initialized_) return;

        const auto discovered = discoverScriptFiles();
        std::unordered_map<std::string, std::filesystem::file_time_type> currentFiles;
        currentFiles.reserve(discovered.size());
        for (const auto& [path, mtime] : discovered) {
            currentFiles.emplace(path, mtime);
        }

        // 1. Unload and remove scripts whose files were deleted or renamed away.
        for (auto it = scripts_.begin(); it != scripts_.end();) {
            if (currentFiles.find((*it)->path) == currentFiles.end()) {
                std::cout << "[LuaScriptManager] Detected removed script: " << (*it)->path << std::endl;
                unloadScript(**it);
                it = scripts_.erase(it);
            } else {
                ++it;
            }
        }

        // 2. Reload modified scripts transactionally.
        for (auto& s : scripts_) {
            auto found = currentFiles.find(s->path);
            if (found != currentFiles.end() && found->second != s->lastModified) {
                s->lastModified = found->second;
                reloadScript(s->path);
            }
        }

        // 3. Load newly added or renamed-to scripts.
        std::unordered_set<std::string> knownPaths;
        knownPaths.reserve(scripts_.size());
        for (const auto& s : scripts_) knownPaths.insert(s->path);

        bool addedAny = false;
        for (const auto& [path, mtime] : discovered) {
            if (knownPaths.find(path) != knownPaths.end()) continue;
            std::cout << "[LuaScriptManager] Detected new script: " << path << std::endl;
            auto info = std::make_unique<ScriptInfo>();
            info->path = path;
            info->lastModified = mtime;
            info->loaded = false;
            info->ownerId = nextScriptOwnerId();
            ScriptInfo* rawInfo = info.get();
            scripts_.push_back(std::move(info));
            addedAny = true;

            if (loadScript(path) && runtimeActive_ && rawInfo->onInit.valid()) {
                auto res = rawInfo->onInit();
                if (!res.valid()) {
                    sol::error err = res;
                    std::cerr << "[Lua] Error in onInit for new script " << path << ": " << err.what() << std::endl;
                }
            }
        }

        if (addedAny) {
            std::sort(scripts_.begin(), scripts_.end(),
                      [](const std::unique_ptr<ScriptInfo>& a, const std::unique_ptr<ScriptInfo>& b) {
                          return a->path < b->path;
                      });
        }
    }

    void LuaScriptManager::exportAPIDefinitions() {
        static const std::string projectConfig = R"json({
    "runtime.version": "Lua 5.4",
    "runtime.path": [
        "?.lua",
        "?/init.lua",
        "scripts/?.lua",
        "scripts/?/init.lua"
    ],
    "diagnostics.globals": [
        "ECS",
        "Input",
        "Physics",
        "Camera",
        "Scene",
        "PivotType",
        "RigidBodyType2D",
        "entities"
    ],
    "workspace.library": [
        "scripts/levi-api"
    ],
    "workspace.checkThirdParty": false,
    "completion.callSnippet": "Both",
    "hint.enable": true,
    "hint.setType": true
}
)json";

        static const std::string scriptsConfig = R"json({
    "runtime.version": "Lua 5.4",
    "runtime.path": [
        "?.lua",
        "?/init.lua"
    ],
    "diagnostics.globals": [
        "ECS",
        "Input",
        "Physics",
        "Camera",
        "Scene",
        "PivotType",
        "RigidBodyType2D",
        "entities"
    ],
    "workspace.library": [
        "levi-api"
    ],
    "workspace.checkThirdParty": false,
    "completion.callSnippet": "Both",
    "hint.enable": true,
    "hint.setType": true
}
)json";

        static const std::string apiDefinitions = R"lua(---@meta

---@class Vector2
---@field x number
---@field y number

---@class Position2D: Vector2
---@class Scale2D: Vector2

---@enum PivotType
PivotType = {
    Percent = 0,
    Pixel = 1
}

---@class Rotation2D
---@field angle number
---@field pivot Vector2
---@field pivotType PivotType

---@class Sprite2D
---@field texturePath string
---@field size Vector2

---@class AABBCollider2D
---@field size Vector2
---@field offset Vector2

---@class CircleCollider2D
---@field radius number
---@field offset Vector2

---@enum RigidBodyType2D
RigidBodyType2D = {
    Static = 0,
    Kinematic = 1,
    Dynamic = 2
}

---@class RigidBody2D
---@field type RigidBodyType2D
---@field linearVelocity Vector2
---@field angularVelocity number
---@field gravityScale number
---@field linearDamping number
---@field angularDamping number
---@field density number
---@field friction number
---@field restitution number
---@field fixedRotation boolean
---@field bullet boolean
---@field enabled boolean
---@field sensor boolean
---@field categoryBits integer
---@field maskBits integer

ECS = {}

---@param name? string
---@return integer? id Returns nil when name is already in use.
function ECS.createEntity(name) end

---@param name string
---@return integer? id Lookup never grants ownership.
function ECS.findEntity(name) end

---@param id integer
---@return boolean deleted Only entities owned by the calling script can be deleted.
function ECS.deleteEntity(id) end

---@param id integer
---@param x number
---@param y number
function ECS.addPosition(id, x, y) end

---@param id integer
---@param x number
---@param y number
function ECS.setPosition(id, x, y) end

---@param id integer
---@return Position2D?
function ECS.getPosition(id) end

---@param id integer
---@param x number
---@param y number
function ECS.addScale(id, x, y) end

---@param id integer
---@param x number
---@param y number
function ECS.setScale(id, x, y) end

---@param id integer
---@return Scale2D?
function ECS.getScale(id) end

---@param id integer
---@param angle number
function ECS.addRotation(id, angle) end

---@param id integer
---@param angle number
function ECS.setRotation(id, angle) end

---@param id integer
---@param x number
---@param y number
---@param pivotType PivotType
function ECS.setRotationPivot(id, x, y, pivotType) end

---@param id integer
---@return Rotation2D?
function ECS.getRotation(id) end

---@param id integer
---@param path string
---@param width number
---@param height number
function ECS.addSprite(id, path, width, height) end

---@param id integer
---@return Sprite2D?
function ECS.getSprite(id) end

---@param id integer
---@param width number
---@param height number
function ECS.addAABBCollider(id, width, height) end

---@param id integer
---@param radius number
function ECS.addCircleCollider(id, radius) end

---@param id integer
---@param bodyType? RigidBodyType2D
function ECS.addRigidBody(id, bodyType) end

---@param id integer
---@return RigidBody2D?
function ECS.getRigidBody(id) end

---@param id integer
---@param zoom? number
function ECS.addCamera(id, zoom) end

---@param id integer
---@return Camera2D?
function ECS.getCamera(id) end

---@param path string
---@return table
function ECS.AssetPath(path) end

---@param name string
---@param defaultValues table
function ECS.defineComponent(name, defaultValues) end

---@param id integer
---@param schemaName string
function ECS.addComponent(id, schemaName) end

---@param id integer
---@param schemaName string
---@param fieldName string
---@param value any
function ECS.setComponentValue(id, schemaName, fieldName, value) end

---@param id integer
---@param schemaName string
---@param fieldName string
---@return any
function ECS.getComponentValue(id, schemaName, fieldName) end

---@param name string
---@param query string[]
---@param callback fun(entityId: integer)
function ECS.registerSystem(name, query, callback) end

Input = {}

---@param key string
---@return boolean
function Input.isKeyDown(key) end

---@param key string
---@return boolean
function Input.isKeyPressed(key) end

---@param key string
---@return boolean
function Input.isKeyReleased(key) end

---@param button integer
---@return boolean
function Input.isMouseButtonDown(button) end

---@param button integer
---@return boolean
function Input.isMouseButtonPressed(button) end

---@return Vector2
function Input.getMousePosition() end

Physics = {}

---@param first integer
---@param second integer
---@return boolean
function Physics.overlaps(first, second) end

---@param ax number
---@param ay number
---@param aw number
---@param ah number
---@param bx number
---@param by number
---@param bw number
---@param bh number
---@return boolean
function Physics.overlapsAABB(ax, ay, aw, ah, bx, by, bw, bh) end

---@param ax number
---@param ay number
---@param ar number
---@param bx number
---@param by number
---@param br number
---@return boolean
function Physics.overlapsCircle(ax, ay, ar, bx, by, br) end

---@param x number Gravity X in pixels per second squared
---@param y number Gravity Y in pixels per second squared
function Physics.setGravity(x, y) end

---@return Vector2
function Physics.getGravity() end

---@param id integer
---@param x number Velocity X in pixels per second
---@param y number Velocity Y in pixels per second
---@return boolean
function Physics.setLinearVelocity(id, x, y) end

---@param id integer
---@return Vector2
function Physics.getLinearVelocity(id) end

---@param id integer
---@param x number Force X in newtons
---@param y number Force Y in newtons
---@return boolean
function Physics.applyForce(id, x, y) end

---@param id integer
---@param x number Impulse X in newton-seconds
---@param y number Impulse Y in newton-seconds
---@return boolean
function Physics.applyImpulse(id, x, y) end

---@param first integer
---@param second integer
---@return boolean
function Physics.isTouching(first, second) end

---@param first integer
---@param second integer
---@return boolean
function Physics.beganContact(first, second) end

---@param first integer
---@param second integer
---@return boolean
function Physics.endedContact(first, second) end

Camera = {}

---@return integer?
function Camera.getActive() end

---@param id integer
---@return boolean
function Camera.setActive(id) end

---@param deltaX number
---@param deltaY number
---@return boolean
function Camera.move(deltaX, deltaY) end

---@param x number
---@param y number
---@return boolean
function Camera.setPosition(x, y) end

---@param zoom number
---@return boolean
function Camera.setZoom(zoom) end

---@return number
function Camera.getZoom() end

---@param intensity number
---@param duration number
---@return boolean
function Camera.shake(intensity, duration) end

---@class Camera2D
---@field zoom number
---@field active boolean
---@field maxShakeOffset number
---@field maxShakeRotation number

Scene = {}

---Queue a scene switch at the end of the current simulation frame.
---@param path string Project-relative .levscene.json or .levscene.bin path
---@return boolean queued
function Scene.load(path) end

---Queue a reload of the active scene.
---@return boolean queued
function Scene.reload() end

---Return the active scene path, relative to the project when possible.
---@return string
function Scene.current() end
)lua";

        try {
            const std::filesystem::path projectRoot(projectPath_);
            const std::filesystem::path scriptsRoot(scriptsFolder_);
            writeTextFileIfChanged(projectRoot / ".luarc.json", projectConfig);
            writeTextFileIfChanged(scriptsRoot / ".luarc.json", scriptsConfig);
            writeTextFileIfChanged(scriptsRoot / "levi-api" / "ecs.lua", apiDefinitions);
            std::cout << "[LuaScriptManager] LuaLS workspace files are ready in: " << scriptsRoot << std::endl;
        } catch (const std::exception& e) {
            lastError_ = e.what();
            std::cerr << "[LuaScriptManager] LSP export warning: " << e.what() << std::endl;
        }
    }
} // namespace Levi
