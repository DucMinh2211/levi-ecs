#include "Levi/LuaScriptManager.h"
#include "Levi/Camera2D.h"
#include "Levi/Components.h"
#include "Levi/Input.h"
#include "Levi/Math.h"
#include "Levi/Physics2D.h"
#include "Levi/SystemManager.h"
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

namespace {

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
        std::vector<flecs::entity_t> entities;
        world->each<ScriptEntityOwner>([&](flecs::entity entity, ScriptEntityOwner& owner) {
            if (owner.id == ownerId) entities.push_back(entity.id());
        });
        for (const auto id : entities) {
            auto entity = world->entity(id);
            if (isOwnedBy(entity, ownerId)) entity.destruct();
        }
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
        ecs["addPosition"] = [world](uint64_t id, float x, float y) { world->entity(id).set<Position2D>({x, y}); };
        ecs["setPosition"] = [world](uint64_t id, float x, float y) { world->entity(id).set<Position2D>({x, y}); };
        ecs["getPosition"] = [world](uint64_t id) -> sol::optional<Position2D> {
            auto e = world->entity(id);
            if (e.is_alive() && e.has<Position2D>()) return *e.get<Position2D>();
            return sol::nullopt;
        };

        // Scale
        ecs["addScale"] = [world](uint64_t id, float x, float y) { world->entity(id).set<Scale2D>({x, y}); };
        ecs["setScale"] = [world](uint64_t id, float x, float y) { world->entity(id).set<Scale2D>({x, y}); };
        ecs["getScale"] = [world](uint64_t id) -> sol::optional<Scale2D> {
            auto e = world->entity(id);
            if (e.is_alive() && e.has<Scale2D>()) return *e.get<Scale2D>();
            return sol::nullopt;
        };

        // Rotation
        ecs["addRotation"] = [world](uint64_t id, float angle) { world->entity(id).set<Rotation2D>({angle}); };
        ecs["setRotation"] = [world](uint64_t id, float angle) {
            auto e = world->entity(id);
            if (e.is_alive()) {
                if (auto rot = e.get_mut<Rotation2D>()) {
                    rot->angle = angle;
                } else {
                    e.set<Rotation2D>({angle});
                }
            }
        };
        ecs["setRotationPivot"] = [world](uint64_t id, float x, float y, PivotType type) {
            auto e = world->entity(id);
            if (e.is_alive()) {
                if (auto rot = e.get_mut<Rotation2D>()) {
                    rot->pivot = {x, y};
                    rot->pivotType = type;
                }
            }
        };
        ecs["getRotation"] = [world](uint64_t id) -> sol::optional<Rotation2D> {
            auto e = world->entity(id);
            if (e.is_alive() && e.has<Rotation2D>()) return *e.get<Rotation2D>();
            return sol::nullopt;
        };

        // Sprite
        ecs["addSprite"] = [this, world](uint64_t id, const std::string& path, float w, float h) {
            std::string fullPath = (std::filesystem::path(this->projectPath_) / path).string();
            world->entity(id).set<Sprite2D>({fullPath, {w, h}});
        };
        ecs["getSprite"] = [world](uint64_t id) -> sol::optional<Sprite2D> {
            auto e = world->entity(id);
            if (e.is_alive() && e.has<Sprite2D>()) return *e.get<Sprite2D>();
            return sol::nullopt;
        };

        ecs["addAABBCollider"] = [world](uint64_t id, float width, float height) {
            auto entity = world->entity(id);
            if (entity.is_alive()) entity.set<AABBCollider2D>({{width, height}, {0.0f, 0.0f}});
        };
        ecs["addCircleCollider"] = [world](uint64_t id, float radius) {
            auto entity = world->entity(id);
            if (entity.is_alive()) entity.set<CircleCollider2D>({radius, {0.0f, 0.0f}});
        };
        ecs["addRigidBody"] = [world](uint64_t id, sol::optional<RigidBodyType2D> type) {
            auto entity = world->entity(id);
            if (!entity.is_alive()) return;
            if (!entity.has<Position2D>()) entity.set<Position2D>({0.0f, 0.0f});
            RigidBody2D body;
            body.type = type.value_or(RigidBodyType2D::Dynamic);
            entity.set<RigidBody2D>(body);
        };
        ecs["getRigidBody"] = [world](uint64_t id) -> sol::optional<RigidBody2D> {
            auto entity = world->entity(id);
            if (entity.is_alive() && entity.has<RigidBody2D>()) return *entity.get<RigidBody2D>();
            return sol::nullopt;
        };
        ecs["addCamera"] = [world](uint64_t id, sol::optional<float> zoom) {
            auto entity = world->entity(id);
            if (!entity.is_alive()) return;
            if (!entity.has<Position2D>()) entity.set<Position2D>({0.0f, 0.0f});
            Camera2D camera;
            camera.zoom = Camera2DSystem::clampZoom(zoom.value_or(1.0f));
            entity.set<Camera2D>(camera);
        };
        ecs["getCamera"] = [world](uint64_t id) -> sol::optional<Camera2D> {
            auto entity = world->entity(id);
            if (entity.is_alive() && entity.has<Camera2D>()) return *entity.get<Camera2D>();
            return sol::nullopt;
        };

        // --- Dynamic Script Components (ECS Abstraction Phase 1) ---

        ecs["AssetPath"] = [this](std::string path) -> sol::table {
            sol::table t = lua_.create_table();
            t["__type"] = "AssetPath";
            t["value"] = path;
            return t;
        };

        ecs["defineComponent"] = [world](std::string name, sol::table defaultValues) {
            ScriptComponentSchema schema;
            schema.name = name;

            for (auto& pair : defaultValues) {
                std::string fieldName = pair.first.as<std::string>();
                ScriptFieldType type = ScriptFieldType::Unknown;
                std::optional<ScriptValue> fieldDefault;

                sol::object val = pair.second;
                if (val.get_type() == sol::type::boolean) {
                    type = ScriptFieldType::Bool;
                    fieldDefault = val.as<bool>();
                } else if (val.get_type() == sol::type::number) {
                    sol::stack::push(val.lua_state(), val);
                    const bool isInteger = lua_isinteger(val.lua_state(), -1) != 0;
                    lua_pop(val.lua_state(), 1);
                    if (isInteger) {
                        type = ScriptFieldType::Int;
                        fieldDefault = val.as<int>();
                    } else {
                        type = ScriptFieldType::Float;
                        fieldDefault = val.as<float>();
                    }
                } else if (val.get_type() == sol::type::string) {
                    type = ScriptFieldType::String;
                    fieldDefault = val.as<std::string>();
                } else if (val.get_type() == sol::type::table) {
                    sol::table t = val.as<sol::table>();
                    if (t["__type"] == "AssetPath") {
                        type = ScriptFieldType::AssetPath;
                        sol::optional<std::string> assetVal = t["value"];
                        fieldDefault = assetVal.value_or(std::string{});
                    }
                }

                schema.fields.push_back({fieldName, type, std::move(fieldDefault)});
            }

            ScriptComponentRegistry::getInstance().registerSchema(schema);
            world->entity(name.c_str()).add<ScriptComponentSchemaTag>();
            std::cout << "[Lua] Defined Component: " << name << " with " << schema.fields.size() << " fields."
                      << std::endl;
        };

        ecs["addComponent"] = [world](uint64_t id, std::string schemaName) {
            auto e = world->entity(id);
            if (!e.is_alive()) return;

            const auto* schema = ScriptComponentRegistry::getInstance().getSchema(schemaName);
            if (!schema) {
                std::cerr << "[Lua] Error: Component schema not found: " << schemaName << std::endl;
                return;
            }

            ScriptComponent comp = makeDefaultScriptComponent(*schema);

            // Attach as a pair (ScriptComponent, schemaName) to allow multiple script components on one entity
            e.set<ScriptComponent>(world->entity(schemaName.c_str()), comp);
        };

        ecs["setComponentValue"] = [world](uint64_t id, std::string schemaName, std::string fieldName,
                                           sol::object value) {
            auto e = world->entity(id);
            if (!e.is_alive()) return;

            auto* comp = e.get_mut<ScriptComponent>(world->entity(schemaName.c_str()));
            if (!comp) return;

            ScriptFieldType declaredType = ScriptFieldType::Unknown;
            if (const auto* schema = ScriptComponentRegistry::getInstance().getSchema(schemaName)) {
                for (const auto& field : schema->fields) {
                    if (field.name == fieldName) {
                        declaredType = field.type;
                        break;
                    }
                }
            }

            if (value.get_type() == sol::type::boolean) {
                comp->values[fieldName] = value.as<bool>();
            } else if (value.get_type() == sol::type::number) {
                if (declaredType == ScriptFieldType::Int) {
                    comp->values[fieldName] = value.as<int>();
                } else if (declaredType == ScriptFieldType::Float) {
                    comp->values[fieldName] = value.as<float>();
                } else {
                    sol::stack::push(value.lua_state(), value);
                    const bool isInteger = lua_isinteger(value.lua_state(), -1) != 0;
                    lua_pop(value.lua_state(), 1);
                    if (isInteger) {
                        comp->values[fieldName] = value.as<int>();
                    } else {
                        comp->values[fieldName] = value.as<float>();
                    }
                }
            } else if (value.get_type() == sol::type::string) {
                comp->values[fieldName] = value.as<std::string>();
            } else if (value.get_type() == sol::type::table) {
                sol::table t = value.as<sol::table>();
                if (t["__type"] == "AssetPath") {
                    comp->values[fieldName] = t.get<std::string>("value");
                }
            }
        };

        ecs["getComponentValue"] = [world](uint64_t id, std::string schemaName, std::string fieldName,
                                           sol::this_state L) -> sol::object {
            auto e = world->entity(id);
            if (!e.is_alive()) return sol::nil;

            const auto* comp = e.get<ScriptComponent>(world->entity(schemaName.c_str()));
            if (!comp) return sol::nil;

            auto it = comp->values.find(fieldName);
            if (it == comp->values.end()) return sol::nil;

            return std::visit([L](auto&& arg) -> sol::object { return sol::make_object(L, arg); }, it->second);
        };

        // --- System Management (ECS Abstraction Phase 2) ---

        ecs["registerSystem"] = [](std::string name, sol::table query, sol::protected_function callback) {
            std::vector<std::string> queryComponents;
            for (auto& pair : query) {
                queryComponents.push_back(pair.second.as<std::string>());
            }
            SystemManager::getInstance().registerSystem(name, queryComponents, callback);
            std::cout << "[Lua] Registered System: " << name << std::endl;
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
        // Keeping this cleanup here also makes project reloads and direct use of
        // LuaScriptManager safe without relying on EngineCore's call order.
        SystemManager::getInstance().clear();

        // Clean up entities created at script top-level as well. Runtime
        // entities have already been removed by stopRuntime().
        for (const auto& script : scripts_) destroyOwnedEntities(world_, script->ownerId);

        // 2. Xóa bỏ mọi tham chiếu Lua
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

        // 3. Ép kiểu hủy máy ảo Lua
        try {
            lua_.collect_garbage();
            lua_ = sol::state();
        } catch (...) {
        }

        world_ = nullptr;
        ScriptComponentRegistry::getInstance().clear();
        initialized_ = false;
        runtimeActive_ = false;
        pendingScenePath_.reset();
        currentScenePath_.clear();
        std::cout << "[LuaScriptManager] Shutdown successful." << std::endl;
    }

    bool LuaScriptManager::loadScript(const std::string& scriptPath) {
        ScriptInfo* info = nullptr;
        for (auto& sPtr : scripts_) {
            if (sPtr->path == scriptPath) {
                info = sPtr.get();
                break;
            }
        }
        if (!info) return false;

        // Tạo môi trường mới để đảm bảo tính cô lập
        info->env = sol::environment(lua_, sol::create, lua_.globals());

        // Give each environment ownership-aware create/delete functions.
        sol::table scriptEcs = lua_.create_table();
        sol::table globalEcs = lua_["ECS"];
        for (auto& pair : globalEcs) {
            scriptEcs[pair.first] = pair.second;
        }

        scriptEcs["createEntity"] = [this, info](sol::optional<std::string> name) -> sol::optional<std::uint64_t> {
            auto id = tryCreateEntity(this->world_, name);
            if (!id) return sol::nullopt;
            this->world_->entity(*id).set<ScriptEntityOwner>({info->ownerId});
            return id;
        };
        scriptEcs["deleteEntity"] = [this, info](std::uint64_t id) {
            if (!this->world_) return false;
            auto entity = this->world_->entity(id);
            if (!isOwnedBy(entity, info->ownerId)) return false;
            entity.destruct();
            return true;
        };
        info->env["ECS"] = scriptEcs;
        // Keep _G inside the isolated environment so scripts cannot bypass
        // ownership checks through the process-global ECS table.
        info->env["_G"] = info->env;

        auto result = lua_.safe_script_file(scriptPath, info->env);
        if (!result.valid()) {
            sol::error err = result;
            std::cerr << "[Lua] Error loading " << scriptPath << ": " << err.what() << std::endl;
            return false;
        }

        info->onInit = info->env["onInit"];
        info->onUpdate = info->env["onUpdate"];
        info->onShutdown = info->env["onShutdown"];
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

        if (runtimeActive_ && info->loaded && info->onShutdown.valid()) {
            auto result = info->onShutdown();
            if (!result.valid()) {
                sol::error err = result;
                std::cerr << "[Lua] Error in onShutdown before reload: " << err.what() << std::endl;
            }
        }

        destroyOwnedEntities(world_, info->ownerId);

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

    void LuaScriptManager::scanScriptsFolder() {
        scripts_.clear();
        if (!std::filesystem::exists(scriptsFolder_)) return;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(scriptsFolder_)) {
            if (entry.is_regular_file() && entry.path().extension() == ".lua") {
                std::string pathStr = entry.path().string();

                // Skip internal engine API and editor configs
                if (pathStr.find("levi-api") != std::string::npos) continue;
                if (pathStr.find("editor-configs") != std::string::npos) continue;
                if (pathStr.find(".git") != std::string::npos) continue;

                auto info = std::make_unique<ScriptInfo>();
                info->path = pathStr;
                info->lastModified = std::filesystem::last_write_time(entry.path());
                info->loaded = false;
                info->ownerId = nextScriptOwnerId();
                scripts_.push_back(std::move(info));
            }
        }
    }

    bool LuaScriptManager::loadAllScripts() {
        if (!initialized_) return false;
        scanScriptsFolder();
        for (auto& s : scripts_) loadScript(s->path);
        return true;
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
        for (auto& s : scripts_) {
            if (!std::filesystem::exists(s->path)) continue;
            auto mt = std::filesystem::last_write_time(s->path);
            if (mt != s->lastModified) {
                s->lastModified = mt;
                reloadScript(s->path);
            }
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
