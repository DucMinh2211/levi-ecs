#include "Inspector.h"

#include "Levi/ScriptComponent.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace Levi {

    namespace {

        bool scriptComponentEquals(const ScriptComponent& a, const ScriptComponent& b) {
            return a.schemaName == b.schemaName && a.values == b.values;
        }

        bool canAssignEntityName(flecs::entity entity, const std::string& candidateName) {
            if (!entity || !entity.is_alive()) return false;
            if (candidateName.empty()) return true;
            const flecs::entity_t parentId = entity.parent() ? entity.parent().id() : 0;
            const flecs::entity_t existing = ecs_lookup_child(entity.world(), parentId, candidateName.c_str());
            return existing == 0 || existing == entity.id() || !ecs_is_alive(entity.world(), existing);
        }

        void assignEntityName(flecs::entity target, const std::string& value) {
            if (!canAssignEntityName(target, value)) return;
            if (value.empty()) {
                target.set_name(nullptr);
            } else {
                target.set_name(value.c_str());
            }
        }

    } // namespace

    Inspector::Inspector() : registry_(ComponentEditorRegistry::createDefault()) {}

    Inspector::Inspector(ComponentEditorRegistry registry) : registry_(std::move(registry)) {}

    void Inspector::render(flecs::entity entity, const std::string& projectPath, UndoRedoManager& history) {
        tracker_.beginFrame(entity);

        ImGui::Begin("Inspector");

        if (!entity || !entity.is_alive()) {
            nameBuffer_.clear();
            nameEditActive_ = false;
            ImGui::Text("No entity selected.");
            tracker_.endFrame();
            ImGui::End();
            return;
        }

        // Entity Name (arbitrary-length std::string buffer, collision-checked per parent scope)
        ImGui::PushID("EntityHeader");
        const std::string nameBefore = entity.name().c_str();
        if (!nameEditActive_) {
            nameBuffer_ = nameBefore;
        }
        ImGui::InputText("Name", &nameBuffer_);
        nameEditActive_ = ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit() && nameBuffer_ != nameBefore) {
            if (canAssignEntityName(entity, nameBuffer_)) {
                applyImmediateEntityEdit(entity, [&](flecs::entity target) { assignEntityName(target, nameBuffer_); });
            } else {
                nameBuffer_ = nameBefore;
            }
        }
        tracker_.trackWidgetEdit<std::string>(entity, history, "Rename Entity", nameBefore,
                                              std::string(entity.name().c_str()), assignEntityName);
        ImGui::PopID();

        ImGui::Separator();

        // --- Registered Native Components ---
        ComponentEditContext editContext{projectPath, history, tracker_};
        ImGui::PushID("NativeComponents");
        for (const auto& entry : registry_.entries()) {
            if (!entry.has || !entry.has(entity)) continue;

            ImGui::PushID(entry.id.c_str());
            const bool open = ImGui::CollapsingHeader(entry.displayName.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
            bool removeRequested = false;
            if (entry.remove && ImGui::BeginPopupContextItem("ComponentContext")) {
                if (ImGui::MenuItem("Remove Component")) {
                    removeRequested = true;
                }
                ImGui::EndPopup();
            }
            if (removeRequested) {
                entry.remove(entity, history);
                ImGui::PopID();
                continue;
            }
            if (open && entry.render) {
                entry.render(entity, editContext);
            }
            ImGui::PopID();
        }
        ImGui::PopID();

        // --- Dynamic Lua Script Components ---
        flecs::world entityWorld = entity.world();
        const auto* scriptRegistry = tryGetScriptComponentRegistry(entityWorld);
        std::vector<std::string> schemaNames;
        if (scriptRegistry) {
            schemaNames.reserve(scriptRegistry->getSchemas().size());
            for (const auto& [schemaName, _] : scriptRegistry->getSchemas()) {
                schemaNames.push_back(schemaName);
            }
            std::sort(schemaNames.begin(), schemaNames.end());
        }

        ImGui::PushID("LuaComponents");
        for (const auto& schemaName : schemaNames) {
            const auto* schemaPtr = scriptRegistry->getSchema(schemaName);
            if (!schemaPtr) continue;
            const auto& schema = *schemaPtr;
            auto schemaEntity = findScriptSchemaEntity(entityWorld, schemaName);
            if (!schemaEntity || !entity.has<ScriptComponent>(schemaEntity)) continue;

            ImGui::PushID(schemaName.c_str());
            const bool open = ImGui::CollapsingHeader(schemaName.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
            bool removeRequested = false;
            if (ImGui::BeginPopupContextItem("LuaComponentContext")) {
                if (ImGui::MenuItem("Remove Component")) {
                    removeRequested = true;
                }
                ImGui::EndPopup();
            }
            if (removeRequested) {
                const ScriptComponent snapshot = *entity.get<ScriptComponent>(schemaEntity);
                history.execute(std::make_unique<LambdaCommand>(
                    "Remove " + schemaName,
                    [entity, schemaName, snapshot]() {
                        applyImmediateEntityEdit(entity, [&](flecs::entity target) {
                            flecs::world targetWorld = target.world();
                            target.set<ScriptComponent>(ensureScriptSchemaEntity(targetWorld, schemaName), snapshot);
                        });
                    },
                    [entity, schemaName]() {
                        applyImmediateEntityEdit(entity, [&](flecs::entity target) {
                            if (auto schemaTarget = findScriptSchemaEntity(target.world(), schemaName)) {
                                target.remove<ScriptComponent>(schemaTarget);
                            }
                        });
                    }));
                ImGui::PopID();
                continue;
            }

            if (open) {
                auto* comp = entity.get_mut<ScriptComponent>(schemaEntity);
                initializeMissingScriptFields(*comp, schema);

                const auto setScriptComp = [schemaName](flecs::entity target, const ScriptComponent& value) {
                    flecs::world targetWorld = target.world();
                    target.set<ScriptComponent>(ensureScriptSchemaEntity(targetWorld, schemaName), value);
                };

                for (const auto& field : schema.fields) {
                    if (field.type == ScriptFieldType::Unknown) continue;

                    ImGui::PushID(field.name.c_str());
                    const ScriptComponent componentBefore = *comp;
                    auto valueIt = comp->values.find(field.name);
                    if (valueIt == comp->values.end()) {
                        valueIt = comp->values.emplace(field.name, defaultScriptFieldValue(field)).first;
                    }
                    ScriptValue& value = valueIt->second;
                    const std::string commandName = "Edit " + schemaName + "." + field.name;

                    switch (field.type) {
                    case ScriptFieldType::Float: {
                        float val = std::get<float>(value);
                        if (ImGui::DragFloat(field.name.c_str(), &val)) {
                            value = val;
                        }
                        tracker_.trackWidgetEdit<ScriptComponent>(entity, history, commandName, componentBefore, *comp,
                                                                  setScriptComp, scriptComponentEquals);
                        break;
                    }
                    case ScriptFieldType::Int: {
                        int val = std::get<int>(value);
                        if (ImGui::DragInt(field.name.c_str(), &val)) {
                            value = val;
                        }
                        tracker_.trackWidgetEdit<ScriptComponent>(entity, history, commandName, componentBefore, *comp,
                                                                  setScriptComp, scriptComponentEquals);
                        break;
                    }
                    case ScriptFieldType::String: {
                        std::string val = std::get<std::string>(value);
                        if (ImGui::InputText(field.name.c_str(), &val)) {
                            value = val;
                        }
                        tracker_.trackWidgetEdit<ScriptComponent>(entity, history, commandName, componentBefore, *comp,
                                                                  setScriptComp, scriptComponentEquals);
                        break;
                    }
                    case ScriptFieldType::AssetPath: {
                        std::string val = std::get<std::string>(value);
                        ImGuiID inputId = 0;
                        const bool dropped =
                            tracker_.drawAssetPathField(field.name.c_str(), val, projectPath, &inputId);
                        value = val;
                        if (dropped) {
                            tracker_.recordImmediateEdit<ScriptComponent>(entity, history, commandName, componentBefore,
                                                                          *comp, setScriptComp, scriptComponentEquals,
                                                                          inputId);
                        } else {
                            tracker_.trackWidgetEdit<ScriptComponent>(entity, history, commandName, componentBefore,
                                                                      *comp, setScriptComp, scriptComponentEquals);
                        }
                        break;
                    }
                    case ScriptFieldType::Bool: {
                        bool val = std::get<bool>(value);
                        if (ImGui::Checkbox(field.name.c_str(), &val)) {
                            value = val;
                            tracker_.recordImmediateEdit<ScriptComponent>(entity, history, commandName, componentBefore,
                                                                          *comp, setScriptComp, scriptComponentEquals);
                        }
                        break;
                    }
                    case ScriptFieldType::Unknown:
                        break;
                    }
                    ImGui::PopID();
                }
            }
            ImGui::PopID();
        }
        ImGui::PopID();

        // --- Add Component Menu ---
        ImGui::Separator();
        if (ImGui::Button("Add Component", ImVec2(ImGui::GetContentRegionAvail().x, 0))) {
            ImGui::OpenPopup("AddComponentPopup");
        }

        if (ImGui::BeginPopup("AddComponentPopup")) {
            ImGui::PushID("AddNative");
            for (const auto& entry : registry_.entries()) {
                if (entry.has && !entry.has(entity) && entry.add && ImGui::MenuItem(entry.displayName.c_str())) {
                    entry.add(entity, history);
                }
            }
            ImGui::PopID();

            if (scriptRegistry && !schemaNames.empty()) {
                ImGui::Separator();
                ImGui::TextDisabled("Lua Components");
                ImGui::PushID("AddLua");
                for (const auto& name : schemaNames) {
                    const auto* schemaPtr = scriptRegistry->getSchema(name);
                    if (!schemaPtr) continue;
                    auto schemaEntity = findScriptSchemaEntity(entityWorld, name);
                    if ((!schemaEntity || !entity.has<ScriptComponent>(schemaEntity)) &&
                        ImGui::MenuItem(name.c_str())) {
                        const ScriptComponent initial = makeDefaultScriptComponent(*schemaPtr);
                        history.execute(std::make_unique<LambdaCommand>(
                            "Add " + name,
                            [entity, name]() {
                                applyImmediateEntityEdit(entity, [&](flecs::entity target) {
                                    if (auto schemaTarget = findScriptSchemaEntity(target.world(), name)) {
                                        target.remove<ScriptComponent>(schemaTarget);
                                    }
                                });
                            },
                            [entity, name, initial]() {
                                applyImmediateEntityEdit(entity, [&](flecs::entity target) {
                                    flecs::world targetWorld = target.world();
                                    target.set<ScriptComponent>(ensureScriptSchemaEntity(targetWorld, name), initial);
                                });
                            }));
                    }
                }
                ImGui::PopID();
            }

            ImGui::EndPopup();
        }

        tracker_.endFrame();
        ImGui::End();
    }

} // namespace Levi
