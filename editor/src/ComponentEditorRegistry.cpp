#include "ComponentEditorRegistry.h"

#include "Levi/Camera2D.h"
#include "Levi/Components.h"

#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <optional>
#include <system_error>

namespace Levi {

    namespace {

        bool pathComponentEquals(const std::string& first, const std::string& second) {
#ifdef _WIN32
            if (first.size() != second.size()) return false;
            for (std::size_t i = 0; i < first.size(); ++i) {
                const auto a = static_cast<unsigned char>(first[i]);
                const auto b = static_cast<unsigned char>(second[i]);
                if (std::tolower(a) != std::tolower(b)) return false;
            }
            return true;
#else
            return first == second;
#endif
        }

        std::filesystem::path normalizeFilesystemPath(const std::filesystem::path& input) {
            std::error_code ec;
            auto canonical = std::filesystem::weakly_canonical(input, ec);
            if (!ec && !canonical.empty()) return canonical;

            auto abs = std::filesystem::absolute(input, ec);
            if (!ec && !abs.empty()) return abs.lexically_normal();
            return input.lexically_normal();
        }

        std::vector<std::string> splitNormalizedComponents(const std::filesystem::path& path) {
            std::vector<std::string> parts;
            for (const auto& part : path) {
                const std::string token = part.string();
                if (token.empty() || token == ".") continue;
                parts.push_back(token);
            }
            return parts;
        }

        std::optional<std::string> relativeIfInsideProject(const std::filesystem::path& candidate,
                                                           const std::vector<std::string>& projectParts) {
            if (projectParts.empty()) return std::nullopt;
            const auto candidateParts = splitNormalizedComponents(candidate);
            if (candidateParts.size() <= projectParts.size()) return std::nullopt;

            for (std::size_t i = 0; i < projectParts.size(); ++i) {
                if (!pathComponentEquals(candidateParts[i], projectParts[i])) return std::nullopt;
            }

            std::string relative;
            for (std::size_t i = projectParts.size(); i < candidateParts.size(); ++i) {
                if (!relative.empty()) relative.push_back('/');
                relative += candidateParts[i];
            }
            return relative;
        }

        bool vectorEquals(const Vector2& a, const Vector2& b) {
            return a.x == b.x && a.y == b.y;
        }

        bool rotationEquals(const Rotation2D& a, const Rotation2D& b) {
            return a.angle == b.angle && a.pivotType == b.pivotType && vectorEquals(a.pivot, b.pivot);
        }

        bool spriteEquals(const Sprite2D& a, const Sprite2D& b) {
            return a.texturePath == b.texturePath && vectorEquals(a.size, b.size);
        }

        bool aabbEquals(const AABBCollider2D& a, const AABBCollider2D& b) {
            return vectorEquals(a.size, b.size) && vectorEquals(a.offset, b.offset);
        }

        bool circleEquals(const CircleCollider2D& a, const CircleCollider2D& b) {
            return a.radius == b.radius && vectorEquals(a.offset, b.offset);
        }

        bool rigidBodyEquals(const RigidBody2D& a, const RigidBody2D& b) {
            return a.type == b.type && vectorEquals(a.linearVelocity, b.linearVelocity) &&
                   a.angularVelocity == b.angularVelocity && a.gravityScale == b.gravityScale &&
                   a.linearDamping == b.linearDamping && a.angularDamping == b.angularDamping &&
                   a.density == b.density && a.friction == b.friction && a.restitution == b.restitution &&
                   a.fixedRotation == b.fixedRotation && a.bullet == b.bullet && a.enabled == b.enabled &&
                   a.sensor == b.sensor && a.categoryBits == b.categoryBits && a.maskBits == b.maskBits;
        }

        bool cameraConfigEquals(const Camera2D& a, const Camera2D& b) {
            return a.zoom == b.zoom && a.active == b.active && a.maxShakeOffset == b.maxShakeOffset &&
                   a.maxShakeRotation == b.maxShakeRotation;
        }

        using CameraActiveSnapshot = std::vector<std::pair<flecs::entity_t, bool>>;

        CameraActiveSnapshot captureCameraActiveStates(flecs::world world) {
            CameraActiveSnapshot states;
            world.query<const Camera2D>().each([&states](flecs::entity entity, const Camera2D& camera) {
                states.emplace_back(entity.id(), camera.active);
            });
            std::sort(states.begin(), states.end(),
                      [](const auto& lhs, const auto& rhs) { return lhs.first < rhs.first; });
            return states;
        }

        void restoreCameraActiveStates(flecs::world world, const CameraActiveSnapshot& states) {
            const bool wasDeferred = world.is_deferred();
            if (wasDeferred) world.defer_suspend();
            for (const auto& [entityId, wasActive] : states) {
                auto entity = world.entity(entityId);
                if (!entity.is_alive() || !entity.has<Camera2D>()) continue;
                if (auto* camera = entity.get_mut<Camera2D>()) {
                    camera->active = wasActive;
                }
            }
            if (wasDeferred) world.defer_resume();
        }

        template <typename T>
        void addSimpleComponentCommand(flecs::entity entity, UndoRedoManager& history, const std::string& label,
                                       const T& defaultValue = T{}) {
            if (!entity || !entity.is_alive() || entity.has<T>()) return;
            history.execute(std::make_unique<LambdaCommand>(
                "Add " + label,
                [entity]() { applyImmediateEntityEdit(entity, [](flecs::entity target) { target.remove<T>(); }); },
                [entity, defaultValue]() {
                    applyImmediateEntityEdit(entity, [&](flecs::entity target) { target.set<T>(defaultValue); });
                }));
        }

        template <typename T>
        void removeSimpleComponentCommand(flecs::entity entity, UndoRedoManager& history, const std::string& label) {
            if (!entity || !entity.is_alive() || !entity.has<T>()) return;
            const T snapshot = *entity.get<T>();
            history.execute(std::make_unique<LambdaCommand>(
                "Remove " + label,
                [entity, snapshot]() {
                    applyImmediateEntityEdit(entity, [&](flecs::entity target) { target.set<T>(snapshot); });
                },
                [entity]() { applyImmediateEntityEdit(entity, [](flecs::entity target) { target.remove<T>(); }); }));
        }

    } // namespace

    std::string normalizeProjectAssetPath(const std::string& rawPath, const std::string& projectPath) {
        if (rawPath.empty()) return {};
        if (projectPath.empty()) return rawPath;

        const std::filesystem::path inputPath(rawPath);
        const std::filesystem::path normalizedProject = normalizeFilesystemPath(std::filesystem::path(projectPath));
        const auto projectParts = splitNormalizedComponents(normalizedProject);

        if (inputPath.is_absolute()) {
            const auto normalizedInput = normalizeFilesystemPath(inputPath);
            if (auto rel = relativeIfInsideProject(normalizedInput, projectParts)) {
                return *rel;
            }
            return rawPath;
        }

        const auto combined = normalizeFilesystemPath(normalizedProject / inputPath);
        if (auto rel = relativeIfInsideProject(combined, projectParts)) {
            return *rel;
        }
        return inputPath.lexically_normal().generic_string();
    }

    void InspectorEditTracker::beginFrame(flecs::entity entity) {
        activeItemsThisFrame_.clear();
        const flecs::entity_t currentId = (entity && entity.is_alive()) ? entity.id() : 0;
        if (currentId != trackedEntityId_) {
            editStartValues_.clear();
            trackedEntityId_ = currentId;
        }
    }

    void InspectorEditTracker::endFrame() {
        for (auto it = editStartValues_.begin(); it != editStartValues_.end();) {
            if (activeItemsThisFrame_.find(it->first) == activeItemsThisFrame_.end()) {
                it = editStartValues_.erase(it);
            } else {
                ++it;
            }
        }
    }

    void InspectorEditTracker::clear() {
        trackedEntityId_ = 0;
        editStartValues_.clear();
        activeItemsThisFrame_.clear();
    }

    bool InspectorEditTracker::drawAssetPathField(const char* label, std::string& path, const std::string& projectPath,
                                                  ImGuiID* outInputItemId) {
        ImGui::InputText(label, &path);
        const ImGuiID inputItemId = ImGui::GetItemID();
        if (outInputItemId) *outInputItemId = inputItemId;

        if (ImGui::IsItemDeactivatedAfterEdit()) {
            path = normalizeProjectAssetPath(path, projectPath);
        }

        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip(
                "Supports absolute paths (converted to relative if inside project) or relative paths to project root.");
        }

        bool committedByDrop = false;
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("LEVI_ASSET_PATH")) {
                const char* raw = static_cast<const char*>(payload->Data);
                const std::size_t maxLen = payload->DataSize > 0 ? static_cast<std::size_t>(payload->DataSize) : 0;
                std::size_t len = 0;
                while (len < maxLen && raw[len] != '\0') ++len;
                path = normalizeProjectAssetPath(std::string(raw, len), projectPath);
                committedByDrop = true;
            }
            ImGui::EndDragDropTarget();
        }
        return committedByDrop;
    }

    void ComponentEditorRegistry::registerComponent(ComponentEditorEntry entry) {
        auto existing = std::find_if(entries_.begin(), entries_.end(),
                                     [&entry](const ComponentEditorEntry& item) { return item.id == entry.id; });
        if (existing != entries_.end()) {
            *existing = std::move(entry);
        } else {
            entries_.push_back(std::move(entry));
        }
    }

    const ComponentEditorEntry* ComponentEditorRegistry::find(const std::string& id) const {
        auto it = std::find_if(entries_.begin(), entries_.end(),
                               [&id](const ComponentEditorEntry& item) { return item.id == id; });
        return it != entries_.end() ? &(*it) : nullptr;
    }

    ComponentEditorRegistry ComponentEditorRegistry::createDefault() {
        ComponentEditorRegistry registry;

        registry.registerComponent({
            "Position2D",
            "Position 2D",
            {},
            [](flecs::entity e) { return e.has<Position2D>(); },
            [](flecs::entity e, UndoRedoManager& history) {
                addSimpleComponentCommand<Position2D>(e, history, "Position 2D");
            },
            [](flecs::entity e, UndoRedoManager& history) {
                removeSimpleComponentCommand<Position2D>(e, history, "Position 2D");
            },
            [](flecs::entity entity, ComponentEditContext& ctx) {
                auto* pos = entity.get_mut<Position2D>();
                const auto setPosition = [](flecs::entity target, const Position2D& value) {
                    target.set<Position2D>(value);
                };

                Position2D before = *pos;
                ImGui::DragFloat("X", &pos->x, 1.0f);
                ctx.tracker.trackWidgetEdit<Position2D>(entity, ctx.history, "Edit Position X", before, *pos,
                                                        setPosition, vectorEquals);

                before = *pos;
                ImGui::DragFloat("Y", &pos->y, 1.0f);
                ctx.tracker.trackWidgetEdit<Position2D>(entity, ctx.history, "Edit Position Y", before, *pos,
                                                        setPosition, vectorEquals);
            },
        });

        registry.registerComponent({
            "Scale2D",
            "Scale 2D",
            {},
            [](flecs::entity e) { return e.has<Scale2D>(); },
            [](flecs::entity e, UndoRedoManager& history) {
                addSimpleComponentCommand<Scale2D>(e, history, "Scale 2D");
            },
            [](flecs::entity e, UndoRedoManager& history) {
                removeSimpleComponentCommand<Scale2D>(e, history, "Scale 2D");
            },
            [](flecs::entity entity, ComponentEditContext& ctx) {
                auto* scale = entity.get_mut<Scale2D>();
                const auto setScale = [](flecs::entity target, const Scale2D& value) { target.set<Scale2D>(value); };

                Scale2D before = *scale;
                ImGui::DragFloat("W", &scale->x, 0.1f, 0.0f, 100.0f);
                ctx.tracker.trackWidgetEdit<Scale2D>(entity, ctx.history, "Edit Scale W", before, *scale, setScale,
                                                     vectorEquals);

                before = *scale;
                ImGui::DragFloat("H", &scale->y, 0.1f, 0.0f, 100.0f);
                ctx.tracker.trackWidgetEdit<Scale2D>(entity, ctx.history, "Edit Scale H", before, *scale, setScale,
                                                     vectorEquals);
            },
        });

        registry.registerComponent({
            "Rotation2D",
            "Rotation 2D",
            {},
            [](flecs::entity e) { return e.has<Rotation2D>(); },
            [](flecs::entity e, UndoRedoManager& history) {
                addSimpleComponentCommand<Rotation2D>(e, history, "Rotation 2D");
            },
            [](flecs::entity e, UndoRedoManager& history) {
                removeSimpleComponentCommand<Rotation2D>(e, history, "Rotation 2D");
            },
            [](flecs::entity entity, ComponentEditContext& ctx) {
                auto* rot = entity.get_mut<Rotation2D>();
                const auto setRotation = [](flecs::entity target, const Rotation2D& value) {
                    target.set<Rotation2D>(value);
                };

                Rotation2D before = *rot;
                ImGui::DragFloat("Angle", &rot->angle, 1.0f, 0.0f, 360.0f);
                ctx.tracker.trackWidgetEdit<Rotation2D>(entity, ctx.history, "Edit Rotation", before, *rot, setRotation,
                                                        rotationEquals);

                ImGui::Separator();
                ImGui::Text("Pivot");

                const char* pivotTypes[] = {"Percent", "Pixel"};
                int currentType = static_cast<int>(rot->pivotType);
                before = *rot;
                if (ImGui::Combo("Pivot Type", &currentType, pivotTypes, IM_ARRAYSIZE(pivotTypes))) {
                    rot->pivotType = static_cast<PivotType>(currentType);
                    ctx.tracker.recordImmediateEdit<Rotation2D>(entity, ctx.history, "Edit Pivot Type", before, *rot,
                                                                setRotation, rotationEquals);
                }

                before = *rot;
                if (rot->pivotType == PivotType::Percent) {
                    ImGui::DragFloat2("Pivot (0-1)", &rot->pivot.x, 0.01f, 0.0f, 1.0f);
                } else {
                    ImGui::DragFloat2("Pivot (Px)", &rot->pivot.x, 1.0f);
                }
                ctx.tracker.trackWidgetEdit<Rotation2D>(entity, ctx.history, "Edit Pivot", before, *rot, setRotation,
                                                        rotationEquals);
            },
        });

        registry.registerComponent({
            "Sprite2D",
            "Sprite 2D",
            {},
            [](flecs::entity e) { return e.has<Sprite2D>(); },
            [](flecs::entity e, UndoRedoManager& history) {
                addSimpleComponentCommand<Sprite2D>(e, history, "Sprite 2D");
            },
            [](flecs::entity e, UndoRedoManager& history) {
                removeSimpleComponentCommand<Sprite2D>(e, history, "Sprite 2D");
            },
            [](flecs::entity entity, ComponentEditContext& ctx) {
                auto* sprite = entity.get_mut<Sprite2D>();
                const auto setSprite = [](flecs::entity target, const Sprite2D& value) { target.set<Sprite2D>(value); };

                Sprite2D before = *sprite;
                ImGuiID inputId = 0;
                const bool dropped =
                    ctx.tracker.drawAssetPathField("Texture", sprite->texturePath, ctx.projectPath, &inputId);
                if (dropped) {
                    ctx.tracker.recordImmediateEdit<Sprite2D>(entity, ctx.history, "Edit Sprite Texture", before,
                                                              *sprite, setSprite, spriteEquals, inputId);
                } else {
                    ctx.tracker.trackWidgetEdit<Sprite2D>(entity, ctx.history, "Edit Sprite Texture", before, *sprite,
                                                          setSprite, spriteEquals);
                }

                before = *sprite;
                ImGui::DragFloat("Size X", &sprite->size.x, 1.0f, 0.0f, 2048.0f);
                ctx.tracker.trackWidgetEdit<Sprite2D>(entity, ctx.history, "Edit Sprite Width", before, *sprite,
                                                      setSprite, spriteEquals);

                before = *sprite;
                ImGui::DragFloat("Size Y", &sprite->size.y, 1.0f, 0.0f, 2048.0f);
                ctx.tracker.trackWidgetEdit<Sprite2D>(entity, ctx.history, "Edit Sprite Height", before, *sprite,
                                                      setSprite, spriteEquals);
            },
        });

        registry.registerComponent({
            "AABBCollider2D",
            "AABB Collider 2D",
            {},
            [](flecs::entity e) { return e.has<AABBCollider2D>(); },
            [](flecs::entity e, UndoRedoManager& history) {
                addSimpleComponentCommand<AABBCollider2D>(e, history, "AABB Collider 2D");
            },
            [](flecs::entity e, UndoRedoManager& history) {
                removeSimpleComponentCommand<AABBCollider2D>(e, history, "AABB Collider 2D");
            },
            [](flecs::entity entity, ComponentEditContext& ctx) {
                auto* collider = entity.get_mut<AABBCollider2D>();
                const auto setCollider = [](flecs::entity target, const AABBCollider2D& value) {
                    target.set<AABBCollider2D>(value);
                };

                AABBCollider2D before = *collider;
                ImGui::DragFloat2("Size", &collider->size.x, 1.0f, 0.0f);
                ctx.tracker.trackWidgetEdit<AABBCollider2D>(entity, ctx.history, "Edit AABB Size", before, *collider,
                                                            setCollider, aabbEquals);

                before = *collider;
                ImGui::DragFloat2("Offset", &collider->offset.x, 1.0f);
                ctx.tracker.trackWidgetEdit<AABBCollider2D>(entity, ctx.history, "Edit AABB Offset", before, *collider,
                                                            setCollider, aabbEquals);
            },
        });

        registry.registerComponent({
            "CircleCollider2D",
            "Circle Collider 2D",
            {},
            [](flecs::entity e) { return e.has<CircleCollider2D>(); },
            [](flecs::entity e, UndoRedoManager& history) {
                addSimpleComponentCommand<CircleCollider2D>(e, history, "Circle Collider 2D");
            },
            [](flecs::entity e, UndoRedoManager& history) {
                removeSimpleComponentCommand<CircleCollider2D>(e, history, "Circle Collider 2D");
            },
            [](flecs::entity entity, ComponentEditContext& ctx) {
                auto* collider = entity.get_mut<CircleCollider2D>();
                const auto setCollider = [](flecs::entity target, const CircleCollider2D& value) {
                    target.set<CircleCollider2D>(value);
                };

                CircleCollider2D before = *collider;
                ImGui::DragFloat("Radius", &collider->radius, 1.0f, 0.0f);
                ctx.tracker.trackWidgetEdit<CircleCollider2D>(entity, ctx.history, "Edit Circle Radius", before,
                                                              *collider, setCollider, circleEquals);

                before = *collider;
                ImGui::DragFloat2("Offset", &collider->offset.x, 1.0f);
                ctx.tracker.trackWidgetEdit<CircleCollider2D>(entity, ctx.history, "Edit Circle Offset", before,
                                                              *collider, setCollider, circleEquals);
            },
        });

        registry.registerComponent({
            "RigidBody2D",
            "Rigid Body 2D",
            {"Position2D"},
            [](flecs::entity e) { return e.has<RigidBody2D>(); },
            [](flecs::entity entity, UndoRedoManager& history) {
                if (!entity || !entity.is_alive() || entity.has<RigidBody2D>()) return;
                const bool hadPosition = entity.has<Position2D>();
                history.execute(std::make_unique<LambdaCommand>(
                    "Add Rigid Body 2D",
                    [entity, hadPosition]() {
                        applyImmediateEntityEdit(entity, [hadPosition](flecs::entity target) {
                            target.remove<RigidBody2D>();
                            if (!hadPosition) target.remove<Position2D>();
                        });
                    },
                    [entity]() {
                        applyImmediateEntityEdit(entity, [](flecs::entity target) {
                            if (!target.has<Position2D>()) target.set<Position2D>({0.0f, 0.0f});
                            target.set<RigidBody2D>({});
                        });
                    }));
            },
            [](flecs::entity e, UndoRedoManager& history) {
                removeSimpleComponentCommand<RigidBody2D>(e, history, "Rigid Body 2D");
            },
            [](flecs::entity entity, ComponentEditContext& ctx) {
                auto* body = entity.get_mut<RigidBody2D>();
                const auto setBody = [](flecs::entity target, const RigidBody2D& value) {
                    target.set<RigidBody2D>(value);
                };
                const auto trackBodyWidget = [&](const char* name, const RigidBody2D& before,
                                                 const RigidBody2D& after) {
                    ctx.tracker.trackWidgetEdit<RigidBody2D>(entity, ctx.history, name, before, after, setBody,
                                                             rigidBodyEquals);
                };
                const auto recordBodyToggle = [&](const char* name, const RigidBody2D& before,
                                                  const RigidBody2D& after) {
                    ctx.tracker.recordImmediateEdit<RigidBody2D>(entity, ctx.history, name, before, after, setBody,
                                                                 rigidBodyEquals);
                };

                const char* bodyTypes[] = {"Static", "Kinematic", "Dynamic"};
                int type = static_cast<int>(body->type);
                RigidBody2D before = *body;
                if (ImGui::Combo("Body Type", &type, bodyTypes, IM_ARRAYSIZE(bodyTypes))) {
                    body->type = static_cast<RigidBodyType2D>(type);
                    recordBodyToggle("Edit Body Type", before, *body);
                }

                before = *body;
                ImGui::DragFloat2("Linear Velocity (px/s)", &body->linearVelocity.x, 1.0f);
                trackBodyWidget("Edit Linear Velocity", before, *body);

                before = *body;
                ImGui::DragFloat("Angular Velocity (deg/s)", &body->angularVelocity, 1.0f);
                trackBodyWidget("Edit Angular Velocity", before, *body);

                before = *body;
                ImGui::DragFloat("Gravity Scale", &body->gravityScale, 0.05f);
                trackBodyWidget("Edit Gravity Scale", before, *body);

                before = *body;
                if (ImGui::DragFloat("Linear Damping", &body->linearDamping, 0.05f, 0.0f, 100.0f)) {
                    body->linearDamping = std::max(0.0f, body->linearDamping);
                }
                trackBodyWidget("Edit Linear Damping", before, *body);

                before = *body;
                if (ImGui::DragFloat("Angular Damping", &body->angularDamping, 0.05f, 0.0f, 100.0f)) {
                    body->angularDamping = std::max(0.0f, body->angularDamping);
                }
                trackBodyWidget("Edit Angular Damping", before, *body);

                ImGui::SeparatorText("Material");
                before = *body;
                if (ImGui::DragFloat("Density", &body->density, 0.05f, 0.0f, 1000.0f)) {
                    body->density = std::max(0.0f, body->density);
                }
                trackBodyWidget("Edit Density", before, *body);

                before = *body;
                if (ImGui::SliderFloat("Friction", &body->friction, 0.0f, 1.0f)) {
                    body->friction = std::clamp(body->friction, 0.0f, 1.0f);
                }
                trackBodyWidget("Edit Friction", before, *body);

                before = *body;
                if (ImGui::SliderFloat("Restitution", &body->restitution, 0.0f, 1.0f)) {
                    body->restitution = std::clamp(body->restitution, 0.0f, 1.0f);
                }
                trackBodyWidget("Edit Restitution", before, *body);

                before = *body;
                if (ImGui::Checkbox("Fixed Rotation", &body->fixedRotation)) {
                    recordBodyToggle("Toggle Fixed Rotation", before, *body);
                }
                before = *body;
                if (ImGui::Checkbox("Continuous (Bullet)", &body->bullet)) {
                    recordBodyToggle("Toggle Bullet", before, *body);
                }
                before = *body;
                if (ImGui::Checkbox("Enabled", &body->enabled)) {
                    recordBodyToggle("Toggle Body Enabled", before, *body);
                }
                before = *body;
                if (ImGui::Checkbox("Sensor", &body->sensor)) {
                    recordBodyToggle("Toggle Sensor", before, *body);
                }

                ImGui::SeparatorText("Collision Filter");
                before = *body;
                ImGui::InputScalar("Category Bits", ImGuiDataType_U32, &body->categoryBits);
                trackBodyWidget("Edit Category Bits", before, *body);

                before = *body;
                ImGui::InputScalar("Mask Bits", ImGuiDataType_U32, &body->maskBits);
                trackBodyWidget("Edit Mask Bits", before, *body);

                if (!entity.has<AABBCollider2D>() && !entity.has<CircleCollider2D>()) {
                    ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.2f, 1.0f),
                                       "Add an AABB or Circle Collider to simulate this body.");
                }
            },
        });

        registry.registerComponent({
            "Camera2D",
            "Camera 2D",
            {"Position2D"},
            [](flecs::entity e) { return e.has<Camera2D>(); },
            [](flecs::entity entity, UndoRedoManager& history) {
                if (!entity || !entity.is_alive() || entity.has<Camera2D>()) return;
                const bool hadPosition = entity.has<Position2D>();
                flecs::world world = entity.world();
                const bool shouldActivate = !Camera2DSystem::findActive(world);
                history.execute(std::make_unique<LambdaCommand>(
                    "Add Camera 2D",
                    [entity, hadPosition]() {
                        applyImmediateEntityEdit(entity, [hadPosition](flecs::entity target) {
                            target.remove<Camera2D>();
                            if (!hadPosition) target.remove<Position2D>();
                        });
                    },
                    [entity, shouldActivate]() {
                        applyImmediateEntityEdit(entity, [shouldActivate](flecs::entity target) {
                            if (!target.has<Position2D>()) target.set<Position2D>({0.0f, 0.0f});
                            Camera2D initial;
                            initial.active = shouldActivate;
                            target.set<Camera2D>(initial);
                        });
                    }));
            },
            [](flecs::entity e, UndoRedoManager& history) {
                removeSimpleComponentCommand<Camera2D>(e, history, "Camera 2D");
            },
            [](flecs::entity entity, ComponentEditContext& ctx) {
                auto* camera = entity.get_mut<Camera2D>();
                const auto setCamera = [](flecs::entity target, const Camera2D& value) {
                    if (auto* current = target.get_mut<Camera2D>()) {
                        current->zoom = value.zoom;
                        current->active = value.active;
                        current->maxShakeOffset = value.maxShakeOffset;
                        current->maxShakeRotation = value.maxShakeRotation;
                    } else {
                        target.set<Camera2D>(value);
                    }
                };

                Camera2D before = *camera;
                if (ImGui::DragFloat("Zoom", &camera->zoom, 0.05f, Camera2DSystem::MinZoom, Camera2DSystem::MaxZoom)) {
                    camera->zoom = Camera2DSystem::clampZoom(camera->zoom);
                }
                ctx.tracker.trackWidgetEdit<Camera2D>(entity, ctx.history, "Edit Camera Zoom", before, *camera,
                                                      setCamera, cameraConfigEquals);

                flecs::world world = entity.world();
                const CameraActiveSnapshot previousActiveStates = captureCameraActiveStates(world);
                bool activeFlag = camera->active;
                if (ImGui::Checkbox("Active Camera", &activeFlag)) {
                    if (activeFlag) {
                        Camera2DSystem::setActive(world, entity.id());
                    } else {
                        camera->active = false;
                    }
                    const CameraActiveSnapshot nextActiveStates = captureCameraActiveStates(world);
                    if (previousActiveStates != nextActiveStates) {
                        ctx.history.record(std::make_unique<LambdaCommand>(
                            "Toggle Active Camera",
                            [world, previousActiveStates]() { restoreCameraActiveStates(world, previousActiveStates); },
                            [world, nextActiveStates]() { restoreCameraActiveStates(world, nextActiveStates); }));
                    }
                }

                before = *camera;
                ImGui::DragFloat("Max Shake Offset", &camera->maxShakeOffset, 0.25f, 0.0f, 1000.0f);
                ctx.tracker.trackWidgetEdit<Camera2D>(entity, ctx.history, "Edit Camera Shake Offset", before, *camera,
                                                      setCamera, cameraConfigEquals);

                before = *camera;
                ImGui::DragFloat("Max Shake Rotation", &camera->maxShakeRotation, 0.1f, 0.0f, 180.0f);
                ctx.tracker.trackWidgetEdit<Camera2D>(entity, ctx.history, "Edit Camera Shake Rotation", before,
                                                      *camera, setCamera, cameraConfigEquals);

                if (camera->shakeRemaining > 0.0f) {
                    ImGui::TextDisabled("Shake remaining: %.2fs", camera->shakeRemaining);
                }
            },
        });

        return registry;
    }

} // namespace Levi
