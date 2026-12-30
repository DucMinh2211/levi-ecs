#include "Levi/SceneSerializer.h"

#include "Levi/ComponentRegistry.h"
#include "Levi/Components.h"
#include "Levi/ScriptComponent.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <limits>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <unordered_map>
#include <variant>
#include <vector>

namespace Levi {
    namespace {

        constexpr std::uint32_t kMaxEntities = 1000000u;
        constexpr std::uint32_t kMaxComponentsPerEntity = 1024u;
        constexpr std::uint32_t kMaxTagsPerEntity = 1024u;
        constexpr std::uint32_t kMaxRelationshipsPerEntity = 1024u;
        constexpr std::uint32_t kMaxScriptsPerEntity = 1024u;
        constexpr std::uint32_t kMaxFieldsPerScript = 1024u;
        constexpr std::size_t kMaxComponentPayloadBytes = 16u * 1024u * 1024u;

        struct ScriptRecord {
            std::string schema;
            std::map<std::string, ScriptValue> values;
        };

        struct RelationshipRecord {
            std::string relation;
            std::int32_t targetIndex = -1;
        };

        struct EntityRecord {
            std::int32_t parent = -1;
            std::string name;
            std::map<std::string, JsonValue> jsonComponents;
            std::map<std::string, std::vector<unsigned char>> binaryComponents;
            std::vector<std::string> tags;
            std::vector<RelationshipRecord> relationships;
            std::vector<ScriptRecord> scripts;
        };

        using Scene = std::vector<EntityRecord>;

        void captureEntity(flecs::entity entity, int parent, const ComponentRegistry& registry, Scene& scene,
                           std::vector<flecs::entity>& capturedEntities,
                           std::unordered_map<flecs::entity_t, std::int32_t>& entityIndexMap) {
            EntityRecord record;
            record.parent = parent;
            record.name = entity.name().c_str();

            for (const auto& codec : registry.components()) {
                if (!codec.has || !codec.has(entity)) continue;
                if (codec.serializeJson) {
                    if (auto jsonVal = codec.serializeJson(entity)) {
                        record.jsonComponents.emplace(codec.name, std::move(*jsonVal));
                    }
                }
                if (codec.serializeBinary) {
                    BinaryWriter writer;
                    codec.serializeBinary(entity, writer);
                    record.binaryComponents.emplace(codec.name, writer.takeBytes());
                }
            }

            for (const auto& tag : registry.tags()) {
                if (tag.has && tag.has(entity)) {
                    record.tags.push_back(tag.name);
                }
            }

            const auto scriptId = entity.world().component<ScriptComponent>().id();
            entity.each(scriptId, flecs::Wildcard, [&record, &entity](flecs::id id) {
                if (const auto* value = entity.get<ScriptComponent>(id.second())) {
                    ScriptRecord script;
                    script.schema =
                        !value->schemaName.empty() ? value->schemaName : std::string(id.second().name().c_str());
                    for (const auto& [name, field] : value->values) script.values[name] = field;
                    record.scripts.push_back(std::move(script));
                }
            });

            const std::int32_t index = static_cast<std::int32_t>(scene.size());
            entityIndexMap[entity.id()] = index;
            capturedEntities.push_back(entity);
            scene.push_back(std::move(record));

            std::vector<flecs::entity> children;
            entity.children([&children](flecs::entity child) {
                if (isSceneEntity(child)) children.push_back(child);
            });
            for (const auto& child : children) {
                captureEntity(child, index, registry, scene, capturedEntities, entityIndexMap);
            }
        }

        Scene captureScene(flecs::world& world) {
            const auto& registry = getComponentRegistry(world);
            (void)world.component<SceneEntityTag>();
            (void)world.component<ScriptComponentSchemaTag>();

            Scene scene;
            std::vector<flecs::entity> capturedEntities;
            std::unordered_map<flecs::entity_t, std::int32_t> entityIndexMap;

            std::vector<flecs::entity> roots;
            auto q = world.query_builder().without(flecs::ChildOf, flecs::Wildcard).build();
            q.each([&roots](flecs::entity entity) {
                if (isSceneEntity(entity)) roots.push_back(entity);
            });
            for (const auto& root : roots) {
                captureEntity(root, -1, registry, scene, capturedEntities, entityIndexMap);
            }

            // Capture registered entity-to-entity relationships after all scene entities have indices.
            for (std::size_t i = 0; i < capturedEntities.size(); ++i) {
                const auto entity = capturedEntities[i];
                for (const auto& rel : registry.relationships()) {
                    const flecs::entity_t relId = rel.relationId(world);
                    entity.each(relId, flecs::Wildcard, [&](flecs::id pairId) {
                        const flecs::entity target = pairId.second();
                        auto it = entityIndexMap.find(target.id());
                        if (it != entityIndexMap.end()) {
                            scene[i].relationships.push_back({rel.name, it->second});
                        }
                    });
                }
            }

            return scene;
        }

        void clearSceneEntities(flecs::world& world) {
            (void)world.component<SceneEntityTag>();
            (void)world.component<ScriptComponentSchemaTag>();

            std::vector<flecs::entity_t> entities;
            auto roots = world.query_builder().without(flecs::ChildOf, flecs::Wildcard).build();
            roots.each([&entities](flecs::entity entity) {
                if (isSceneEntity(entity)) entities.push_back(entity.id());
            });
            auto children = world.query_builder().with(flecs::ChildOf, flecs::Wildcard).build();
            children.each([&entities](flecs::entity entity) {
                if (isSceneEntity(entity)) entities.push_back(entity.id());
            });
            for (auto it = entities.rbegin(); it != entities.rend(); ++it) {
                auto entity = world.entity(*it);
                if (entity.is_alive()) entity.destruct();
            }
        }

        void validateSceneTopology(const Scene& scene) {
            if (scene.size() > kMaxEntities) throw std::runtime_error("scene exceeds maximum entity limit");
            for (std::size_t i = 0; i < scene.size(); ++i) {
                const auto parent = scene[i].parent;
                if (parent < -1 || (parent >= 0 && static_cast<std::size_t>(parent) >= i)) {
                    throw std::runtime_error("invalid parent index in scene");
                }
                for (const auto& rel : scene[i].relationships) {
                    if (rel.targetIndex < 0 || static_cast<std::size_t>(rel.targetIndex) >= scene.size()) {
                        throw std::runtime_error("invalid relationship target index in scene");
                    }
                }
            }
        }

        void restoreScene(flecs::world& world, const Scene& scene, bool fromBinaryPayload) {
            validateSceneTopology(scene);

            const auto& registry = getComponentRegistry(world);
            const bool deferred = world.is_deferred();
            if (deferred) world.defer_suspend();

            clearSceneEntities(world);

            std::vector<flecs::entity> entities;
            entities.reserve(scene.size());

            // Pass 1: create entities, hierarchy, names, components, tags, and Lua script components.
            for (const auto& record : scene) {
                auto entity = markSceneEntity(world.entity());
                if (record.parent >= 0 && static_cast<std::size_t>(record.parent) < entities.size()) {
                    entity.child_of(entities[static_cast<std::size_t>(record.parent)]);
                }
                if (!record.name.empty()) {
                    entity.set_name(record.name.c_str());
                }

                if (fromBinaryPayload) {
                    for (const auto& [compName, bytes] : record.binaryComponents) {
                        const auto* codec = registry.findComponent(compName);
                        if (!codec || !codec->deserializeBinary) continue; // Gracefully ignore unknown components.
                        BinaryReader reader(bytes);
                        codec->deserializeBinary(entity, reader);
                        if (!reader.eof()) {
                            throw std::runtime_error("trailing bytes in binary component payload: " + compName);
                        }
                    }
                } else {
                    for (const auto& [compName, jsonVal] : record.jsonComponents) {
                        const auto* codec = registry.findComponent(compName);
                        if (!codec || !codec->deserializeJson) continue; // Gracefully ignore unknown components.
                        codec->deserializeJson(entity, jsonVal);
                    }
                }

                for (const auto& tagName : record.tags) {
                    if (const auto* tag = registry.findTag(tagName); tag && tag->add) {
                        tag->add(entity);
                    }
                }

                for (const auto& script : record.scripts) {
                    auto schema = ensureScriptSchemaEntity(world, script.schema);
                    ScriptComponent component;
                    component.schemaName = script.schema;
                    for (const auto& [name, value] : script.values) component.values[name] = value;
                    entity.set<ScriptComponent>(schema, component);
                }

                entities.push_back(entity);
            }

            // Pass 2: restore registered entity-to-entity relationships after all targets exist.
            for (std::size_t i = 0; i < scene.size(); ++i) {
                for (const auto& rel : scene[i].relationships) {
                    const auto* meta = registry.findRelationship(rel.relation);
                    if (!meta || !meta->relationId) continue;
                    const flecs::entity_t relId = meta->relationId(world);
                    entities[i].add(relId, entities[static_cast<std::size_t>(rel.targetIndex)].id());
                }
            }

            if (deferred) world.defer_resume();
        }

        // --- JSON Serialization / Parsing ---

        std::string escapeJson(const std::string& value) {
            std::ostringstream out;
            for (unsigned char c : value) {
                switch (c) {
                case '\\':
                    out << "\\\\";
                    break;
                case '"':
                    out << "\\\"";
                    break;
                case '\n':
                    out << "\\n";
                    break;
                case '\r':
                    out << "\\r";
                    break;
                case '\t':
                    out << "\\t";
                    break;
                default:
                    if (c < 0x20)
                        out << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c)
                            << std::dec;
                    else
                        out << static_cast<char>(c);
                }
            }
            return out.str();
        }

        void writeJsonValue(std::ostream& out, const JsonValue& node) {
            if (node.isNull()) {
                out << "null";
            } else if (node.isBool()) {
                out << (node.boolean() ? "true" : "false");
            } else if (node.isNumber()) {
                out << node.number();
            } else if (node.isString()) {
                out << '"' << escapeJson(node.string()) << '"';
            } else if (node.isArray()) {
                out << '[';
                const auto& arr = node.array();
                for (std::size_t i = 0; i < arr.size(); ++i) {
                    if (i > 0) out << ',';
                    writeJsonValue(out, arr[i]);
                }
                out << ']';
            } else if (node.isObject()) {
                out << '{';
                bool first = true;
                for (const auto& [key, val] : node.object()) {
                    if (!first) out << ',';
                    first = false;
                    out << '"' << escapeJson(key) << "\":";
                    writeJsonValue(out, val);
                }
                out << '}';
            }
        }

        class JsonParser {
        public:
            explicit JsonParser(const std::string& source) : source_(source) {}
            JsonValue parse() {
                JsonValue result = parseValue(0);
                whitespace();
                if (position_ != source_.size()) fail("unexpected trailing data");
                return result;
            }

        private:
            static constexpr int kMaxDepth = 64;

            JsonValue parseValue(int depth) {
                if (depth > kMaxDepth) fail("json nesting depth exceeded");
                whitespace();
                if (position_ >= source_.size()) fail("unexpected end of input");
                const char c = source_[position_];
                if (c == '{') return JsonValue{parseObject(depth + 1)};
                if (c == '[') return JsonValue{parseArray(depth + 1)};
                if (c == '"') return JsonValue{parseString()};
                if (c == 't') {
                    literal("true");
                    return JsonValue{true};
                }
                if (c == 'f') {
                    literal("false");
                    return JsonValue{false};
                }
                if (c == 'n') {
                    literal("null");
                    return JsonValue{nullptr};
                }
                return JsonValue{parseNumber()};
            }

            JsonValue::Object parseObject(int depth) {
                JsonValue::Object result;
                expect('{');
                whitespace();
                if (take('}')) return result;
                while (true) {
                    whitespace();
                    const std::string key = parseString();
                    expect(':');
                    result[key] = parseValue(depth);
                    whitespace();
                    if (take('}')) break;
                    expect(',');
                }
                return result;
            }

            JsonValue::Array parseArray(int depth) {
                JsonValue::Array result;
                expect('[');
                whitespace();
                if (take(']')) return result;
                while (true) {
                    result.push_back(parseValue(depth));
                    whitespace();
                    if (take(']')) break;
                    expect(',');
                }
                return result;
            }

            std::string parseString() {
                expect('"');
                std::string result;
                while (position_ < source_.size()) {
                    char c = source_[position_++];
                    if (c == '"') return result;
                    if (c != '\\') {
                        result += c;
                        continue;
                    }
                    if (position_ >= source_.size()) fail("invalid string escape");
                    c = source_[position_++];
                    switch (c) {
                    case '"':
                        result += '"';
                        break;
                    case '\\':
                        result += '\\';
                        break;
                    case '/':
                        result += '/';
                        break;
                    case 'b':
                        result += '\b';
                        break;
                    case 'f':
                        result += '\f';
                        break;
                    case 'n':
                        result += '\n';
                        break;
                    case 'r':
                        result += '\r';
                        break;
                    case 't':
                        result += '\t';
                        break;
                    case 'u': {
                        if (position_ + 4 > source_.size()) fail("truncated unicode escape");
                        unsigned int code = 0;
                        for (int i = 0; i < 4; ++i) {
                            const char h = source_[position_++];
                            code <<= 4u;
                            if (h >= '0' && h <= '9')
                                code |= static_cast<unsigned int>(h - '0');
                            else if (h >= 'a' && h <= 'f')
                                code |= static_cast<unsigned int>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F')
                                code |= static_cast<unsigned int>(h - 'A' + 10);
                            else
                                fail("invalid hex digit in unicode escape");
                        }
                        if (code <= 0x7Fu) {
                            result += static_cast<char>(code);
                        } else if (code <= 0x7FFu) {
                            result += static_cast<char>(0xC0u | (code >> 6u));
                            result += static_cast<char>(0x80u | (code & 0x3Fu));
                        } else {
                            result += static_cast<char>(0xE0u | (code >> 12u));
                            result += static_cast<char>(0x80u | ((code >> 6u) & 0x3Fu));
                            result += static_cast<char>(0x80u | (code & 0x3Fu));
                        }
                        break;
                    }
                    default:
                        fail("unsupported string escape");
                    }
                }
                fail("unterminated string");
            }

            double parseNumber() {
                const std::size_t start = position_;
                while (position_ < source_.size()) {
                    const char c = source_[position_];
                    if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E')
                        ++position_;
                    else
                        break;
                }
                if (start == position_) fail("expected value");
                const std::string token = source_.substr(start, position_ - start);
                std::size_t consumed = 0;
                const double parsed = std::stod(token, &consumed);
                if (consumed != token.size() || !std::isfinite(parsed)) fail("invalid number");
                return parsed;
            }

            void whitespace() {
                while (position_ < source_.size() && std::isspace(static_cast<unsigned char>(source_[position_])))
                    ++position_;
            }
            bool take(char expected) {
                whitespace();
                if (position_ < source_.size() && source_[position_] == expected) {
                    ++position_;
                    return true;
                }
                return false;
            }
            void expect(char expected) {
                if (!take(expected)) fail(std::string("expected '") + expected + "'");
            }
            void literal(const char* text) {
                const auto size = std::strlen(text);
                if (source_.compare(position_, size, text) != 0) fail("invalid literal");
                position_ += size;
            }
            [[noreturn]] void fail(const std::string& message) const {
                throw std::runtime_error(message + " at byte " + std::to_string(position_));
            }

            const std::string& source_;
            std::size_t position_ = 0;
        };

        std::string sceneToJson(const Scene& scene) {
            std::ostringstream out;
            out << std::setprecision(std::numeric_limits<float>::max_digits10);
            out << "{\n  \"format\": \"levi.scene\",\n  \"version\": 2,\n  \"entities\": [\n";
            for (std::size_t i = 0; i < scene.size(); ++i) {
                const auto& entity = scene[i];
                out << "    {\"parent\":" << entity.parent << ",\"name\":\"" << escapeJson(entity.name)
                    << "\",\"components\":{";
                bool firstComp = true;
                for (const auto& [compName, compVal] : entity.jsonComponents) {
                    if (!firstComp) out << ',';
                    firstComp = false;
                    out << '"' << escapeJson(compName) << "\":";
                    writeJsonValue(out, compVal);
                }
                out << "},\"tags\":[";
                for (std::size_t t = 0; t < entity.tags.size(); ++t) {
                    if (t > 0) out << ',';
                    out << '"' << escapeJson(entity.tags[t]) << '"';
                }
                out << "],\"relationships\":[";
                for (std::size_t r = 0; r < entity.relationships.size(); ++r) {
                    if (r > 0) out << ',';
                    out << "{\"relation\":\"" << escapeJson(entity.relationships[r].relation)
                        << "\",\"target\":" << entity.relationships[r].targetIndex << '}';
                }
                out << "],\"scripts\":[";
                for (std::size_t s = 0; s < entity.scripts.size(); ++s) {
                    if (s > 0) out << ',';
                    const auto& script = entity.scripts[s];
                    out << "{\"schema\":\"" << escapeJson(script.schema) << "\",\"values\":{";
                    bool firstVal = true;
                    for (const auto& [name, value] : script.values) {
                        if (!firstVal) out << ',';
                        firstVal = false;
                        out << '"' << escapeJson(name) << "\":";
                        std::visit(
                            [&out](const auto& item) {
                                using T = std::decay_t<decltype(item)>;
                                if constexpr (std::is_same_v<T, float>)
                                    out << "{\"t\":\"f\",\"v\":" << item << '}';
                                else if constexpr (std::is_same_v<T, int>)
                                    out << "{\"t\":\"i\",\"v\":" << item << '}';
                                else if constexpr (std::is_same_v<T, std::string>)
                                    out << "{\"t\":\"s\",\"v\":\"" << escapeJson(item) << "\"}";
                                else
                                    out << "{\"t\":\"b\",\"v\":" << (item ? "true" : "false") << '}';
                            },
                            value);
                    }
                    out << "}}";
                }
                out << "]}" << (i + 1 < scene.size() ? ",\n" : "\n");
            }
            out << "  ]\n}\n";
            return out.str();
        }

        Scene sceneFromJson(const std::string& source) {
            const JsonValue root = JsonParser(source).parse();
            if (root.at("format").string() != "levi.scene") throw std::runtime_error("unsupported scene format");
            const int version = static_cast<int>(root.at("version").number());
            if (version != 1 && version != 2) throw std::runtime_error("unsupported scene version");

            const auto& entitiesJson = root.at("entities").array();
            if (entitiesJson.size() > kMaxEntities) throw std::runtime_error("scene exceeds entity limit");

            Scene scene;
            scene.reserve(entitiesJson.size());
            for (const auto& item : entitiesJson) {
                EntityRecord record;
                record.parent = static_cast<std::int32_t>(item.at("parent").number());
                record.name = item.at("name").string();

                const auto& comps = item.at("components").object();
                if (comps.size() > kMaxComponentsPerEntity) throw std::runtime_error("entity exceeds component limit");
                for (const auto& [compName, compJson] : comps) {
                    record.jsonComponents.emplace(compName, compJson);
                }

                if (const auto& obj = item.object(); obj.count("tags")) {
                    const auto& tagsArr = obj.at("tags").array();
                    if (tagsArr.size() > kMaxTagsPerEntity) throw std::runtime_error("entity exceeds tag limit");
                    for (const auto& tagVal : tagsArr) record.tags.push_back(tagVal.string());
                }

                if (const auto& obj = item.object(); obj.count("relationships")) {
                    const auto& relArr = obj.at("relationships").array();
                    if (relArr.size() > kMaxRelationshipsPerEntity)
                        throw std::runtime_error("entity exceeds relationship limit");
                    for (const auto& relVal : relArr) {
                        record.relationships.push_back(
                            {relVal.at("relation").string(), static_cast<std::int32_t>(relVal.at("target").number())});
                    }
                }

                if (const auto& obj = item.object(); obj.count("scripts")) {
                    const auto& scriptsArr = obj.at("scripts").array();
                    if (scriptsArr.size() > kMaxScriptsPerEntity)
                        throw std::runtime_error("entity exceeds script limit");
                    for (const auto& scriptItem : scriptsArr) {
                        ScriptRecord script;
                        script.schema = scriptItem.at("schema").string();
                        const auto& vals = scriptItem.at("values").object();
                        if (vals.size() > kMaxFieldsPerScript)
                            throw std::runtime_error("script exceeds field count limit");
                        for (const auto& [name, entry] : vals) {
                            const auto& type = entry.at("t").string();
                            const auto& value = entry.at("v");
                            if (type == "f")
                                script.values[name] = static_cast<float>(value.number());
                            else if (type == "i")
                                script.values[name] = static_cast<int>(value.number());
                            else if (type == "s")
                                script.values[name] = value.string();
                            else if (type == "b")
                                script.values[name] = value.boolean();
                            else
                                throw std::runtime_error("unsupported script value type");
                        }
                        record.scripts.push_back(std::move(script));
                    }
                }

                scene.push_back(std::move(record));
            }
            return scene;
        }

        // --- Portable Field-Wise Binary Format (LEVISCN2) + Legacy LEVISCN1 Migration ---

        std::vector<unsigned char> sceneToBinary(const Scene& scene) {
            BinaryWriter out;
            const unsigned char magic[8] = {'L', 'E', 'V', 'I', 'S', 'C', 'N', '2'};
            out.writeBytes(magic, 8);
            out.writeU32(2u); // Format version 2 (portable little-endian, length-prefixed components)
            out.writeU32(static_cast<std::uint32_t>(scene.size()));

            for (const auto& entity : scene) {
                out.writeI32(entity.parent);
                out.writeString(entity.name);

                out.writeU32(static_cast<std::uint32_t>(entity.binaryComponents.size()));
                for (const auto& [compName, payload] : entity.binaryComponents) {
                    if (payload.size() > kMaxComponentPayloadBytes) {
                        throw std::runtime_error("component binary payload exceeds limit: " + compName);
                    }
                    out.writeString(compName);
                    out.writeU32(static_cast<std::uint32_t>(payload.size()));
                    out.writeBytes(payload.data(), payload.size());
                }

                out.writeU32(static_cast<std::uint32_t>(entity.tags.size()));
                for (const auto& tag : entity.tags) out.writeString(tag);

                out.writeU32(static_cast<std::uint32_t>(entity.relationships.size()));
                for (const auto& rel : entity.relationships) {
                    out.writeString(rel.relation);
                    out.writeI32(rel.targetIndex);
                }

                out.writeU32(static_cast<std::uint32_t>(entity.scripts.size()));
                for (const auto& script : entity.scripts) {
                    out.writeString(script.schema);
                    out.writeU32(static_cast<std::uint32_t>(script.values.size()));
                    for (const auto& [name, value] : script.values) {
                        out.writeString(name);
                        out.writeU8(static_cast<std::uint8_t>(value.index()));
                        std::visit(
                            [&out](const auto& item) {
                                using T = std::decay_t<decltype(item)>;
                                if constexpr (std::is_same_v<T, float>)
                                    out.writeF32(item);
                                else if constexpr (std::is_same_v<T, int>)
                                    out.writeI32(static_cast<std::int32_t>(item));
                                else if constexpr (std::is_same_v<T, std::string>)
                                    out.writeString(item);
                                else
                                    out.writeBool(item);
                            },
                            value);
                    }
                }
            }
            return out.takeBytes();
        }

        Scene sceneFromBinaryV2(const unsigned char* payload, std::size_t size) {
            BinaryReader reader(payload, size);
            const std::uint32_t version = reader.readU32();
            if (version != 2u) throw std::runtime_error("unsupported LEVISCN2 version");

            const std::uint32_t count = reader.readU32();
            if (count > kMaxEntities) throw std::runtime_error("binary scene exceeds maximum entity count");

            Scene scene;
            scene.reserve(count);
            for (std::uint32_t i = 0; i < count; ++i) {
                EntityRecord entity;
                entity.parent = reader.readI32();
                entity.name = reader.readString();

                const std::uint32_t compCount = reader.readU32();
                if (compCount > kMaxComponentsPerEntity)
                    throw std::runtime_error("binary entity exceeds component limit");
                for (std::uint32_t c = 0; c < compCount; ++c) {
                    const std::string compName = reader.readString();
                    const std::uint32_t payloadSize = reader.readU32();
                    entity.binaryComponents.emplace(compName, reader.readBytes(payloadSize, kMaxComponentPayloadBytes));
                }

                const std::uint32_t tagCount = reader.readU32();
                if (tagCount > kMaxTagsPerEntity) throw std::runtime_error("binary entity exceeds tag limit");
                for (std::uint32_t t = 0; t < tagCount; ++t) entity.tags.push_back(reader.readString());

                const std::uint32_t relCount = reader.readU32();
                if (relCount > kMaxRelationshipsPerEntity)
                    throw std::runtime_error("binary entity exceeds relationship limit");
                for (std::uint32_t r = 0; r < relCount; ++r) {
                    const std::string relation = reader.readString();
                    const std::int32_t target = reader.readI32();
                    entity.relationships.push_back({relation, target});
                }

                const std::uint32_t scriptCount = reader.readU32();
                if (scriptCount > kMaxScriptsPerEntity) throw std::runtime_error("binary entity exceeds script limit");
                for (std::uint32_t s = 0; s < scriptCount; ++s) {
                    ScriptRecord script;
                    script.schema = reader.readString();
                    const std::uint32_t valueCount = reader.readU32();
                    if (valueCount > kMaxFieldsPerScript) throw std::runtime_error("binary script exceeds field limit");
                    for (std::uint32_t v = 0; v < valueCount; ++v) {
                        const std::string name = reader.readString();
                        switch (reader.readU8()) {
                        case 0:
                            script.values[name] = reader.readF32();
                            break;
                        case 1:
                            script.values[name] = static_cast<int>(reader.readI32());
                            break;
                        case 2:
                            script.values[name] = reader.readString();
                            break;
                        case 3:
                            script.values[name] = reader.readBool();
                            break;
                        default:
                            throw std::runtime_error("invalid binary script value type");
                        }
                    }
                    entity.scripts.push_back(std::move(script));
                }

                scene.push_back(std::move(entity));
            }

            if (!reader.eof()) throw std::runtime_error("trailing bytes in binary scene");
            return scene;
        }

        // Legacy LEVISCN1 reader for format migration of older binary scenes.
        Scene sceneFromBinaryV1(const unsigned char* payload, std::size_t size) {
            BinaryReader reader(payload, size);
            const std::uint32_t count = reader.readU32();
            if (count > kMaxEntities) throw std::runtime_error("legacy binary scene exceeds maximum entity count");

            Scene scene;
            scene.reserve(count);
            for (std::uint32_t i = 0; i < count; ++i) {
                EntityRecord entity;
                entity.parent = reader.readI32();
                entity.name = reader.readString();
                const std::uint8_t mask = reader.readU8();

                auto packF32Pair = [&](const char* compName) {
                    BinaryWriter w;
                    w.writeF32(reader.readF32());
                    w.writeF32(reader.readF32());
                    entity.binaryComponents.emplace(compName, w.takeBytes());
                };

                if (mask & 1u) packF32Pair("Position2D");
                if (mask & 2u) packF32Pair("Scale2D");
                if (mask & 4u) {
                    // Legacy LEVISCN1 wrote Rotation2D as angle (f32), pivot (f32, f32), pivotType (int32).
                    BinaryWriter w;
                    w.writeF32(reader.readF32());
                    w.writeF32(reader.readF32());
                    w.writeF32(reader.readF32());
                    w.writeU8(static_cast<std::uint8_t>(reader.readI32()));
                    entity.binaryComponents.emplace("Rotation2D", w.takeBytes());
                }
                if (mask & 8u) {
                    BinaryWriter w;
                    w.writeString(reader.readString());
                    w.writeF32(reader.readF32());
                    w.writeF32(reader.readF32());
                    entity.binaryComponents.emplace("Sprite2D", w.takeBytes());
                }
                if (mask & 16u) {
                    BinaryWriter w;
                    w.writeF32(reader.readF32());
                    w.writeF32(reader.readF32());
                    w.writeF32(reader.readF32());
                    w.writeF32(reader.readF32());
                    entity.binaryComponents.emplace("AABBCollider2D", w.takeBytes());
                }
                if (mask & 32u) {
                    BinaryWriter w;
                    w.writeF32(reader.readF32());
                    w.writeF32(reader.readF32());
                    w.writeF32(reader.readF32());
                    entity.binaryComponents.emplace("CircleCollider2D", w.takeBytes());
                }
                if (mask & 64u) {
                    BinaryWriter w;
                    w.writeF32(reader.readF32());
                    w.writeBool(reader.readU8() != 0u);
                    w.writeF32(reader.readF32());
                    w.writeF32(reader.readF32());
                    entity.binaryComponents.emplace("Camera2D", w.takeBytes());
                }
                if (mask & 128u) {
                    BinaryWriter w;
                    w.writeU8(reader.readU8());
                    w.writeF32(reader.readF32());
                    w.writeF32(reader.readF32());
                    w.writeF32(reader.readF32());
                    w.writeF32(reader.readF32());
                    w.writeF32(reader.readF32());
                    w.writeF32(reader.readF32());
                    w.writeF32(reader.readF32());
                    w.writeF32(reader.readF32());
                    w.writeF32(reader.readF32());
                    w.writeBool(reader.readU8() != 0u);
                    w.writeBool(reader.readU8() != 0u);
                    w.writeBool(reader.readU8() != 0u);
                    w.writeBool(reader.readU8() != 0u);
                    w.writeU32(reader.readU32());
                    w.writeU32(reader.readU32());
                    entity.binaryComponents.emplace("RigidBody2D", w.takeBytes());
                }

                const std::uint32_t scriptCount = reader.readU32();
                if (scriptCount > kMaxScriptsPerEntity)
                    throw std::runtime_error("legacy binary entity exceeds script limit");
                for (std::uint32_t s = 0; s < scriptCount; ++s) {
                    ScriptRecord script;
                    script.schema = reader.readString();
                    const std::uint32_t valueCount = reader.readU32();
                    if (valueCount > kMaxFieldsPerScript)
                        throw std::runtime_error("legacy binary script exceeds field limit");
                    for (std::uint32_t v = 0; v < valueCount; ++v) {
                        const std::string name = reader.readString();
                        switch (reader.readU8()) {
                        case 0:
                            script.values[name] = reader.readF32();
                            break;
                        case 1:
                            script.values[name] = static_cast<int>(reader.readI32());
                            break;
                        case 2:
                            script.values[name] = reader.readString();
                            break;
                        case 3:
                            script.values[name] = reader.readBool();
                            break;
                        default:
                            throw std::runtime_error("invalid legacy binary script value");
                        }
                    }
                    entity.scripts.push_back(std::move(script));
                }

                scene.push_back(std::move(entity));
            }

            if (!reader.eof()) throw std::runtime_error("trailing bytes in legacy binary scene");
            return scene;
        }

        Scene sceneFromBinary(const std::vector<unsigned char>& data) {
            if (data.size() < 8) throw std::runtime_error("invalid binary scene header");
            if (std::memcmp(data.data(), "LEVISCN2", 8) == 0) {
                return sceneFromBinaryV2(data.data() + 8, data.size() - 8);
            }
            if (std::memcmp(data.data(), "LEVISCN1", 8) == 0) {
                return sceneFromBinaryV1(data.data() + 8, data.size() - 8);
            }
            throw std::runtime_error("invalid binary scene header");
        }

        bool setError(std::string* error, const std::string& value) {
            if (error) *error = value;
            return false;
        }

        // Writes data to a sibling temporary file and atomically swaps it into place
        // (using a backup when replacing an existing file on Windows) so a failed write
        // can never truncate the active scene file.
        bool writeFileAtomically(const std::filesystem::path& targetPath, const char* data, std::size_t size,
                                 std::string* error) {
            try {
                if (targetPath.has_parent_path()) {
                    std::filesystem::create_directories(targetPath.parent_path());
                }

                static std::atomic_uint64_t tempCounter{1};
                const std::string suffix =
                    ".tmp." + std::to_string(tempCounter.fetch_add(1, std::memory_order_relaxed));
                const std::filesystem::path tempPath(targetPath.string() + suffix);
                const std::filesystem::path backupPath(targetPath.string() + ".bak");

                {
                    std::ofstream file(tempPath, std::ios::binary | std::ios::trunc);
                    if (!file) return setError(error, "cannot open temporary scene file: " + tempPath.string());
                    file.write(data, static_cast<std::streamsize>(size));
                    file.flush();
                    if (!file.good()) {
                        file.close();
                        std::error_code rmEc;
                        std::filesystem::remove(tempPath, rmEc);
                        return setError(error, "failed writing temporary scene file: " + tempPath.string());
                    }
                }

                std::error_code ec;
                const bool targetExists = std::filesystem::exists(targetPath, ec) && !ec;
                if (targetExists) {
                    std::filesystem::remove(backupPath, ec);
                    ec.clear();
                    std::filesystem::rename(targetPath, backupPath, ec);
                    if (ec) {
                        std::error_code rmEc;
                        std::filesystem::remove(tempPath, rmEc);
                        return setError(error, "failed backing up existing scene file: " + ec.message());
                    }
                }

                ec.clear();
                std::filesystem::rename(tempPath, targetPath, ec);
                if (ec) {
                    const std::string renameError = ec.message();
                    if (targetExists) {
                        std::error_code restoreEc;
                        std::filesystem::rename(backupPath, targetPath, restoreEc);
                    }
                    std::error_code rmEc;
                    std::filesystem::remove(tempPath, rmEc);
                    return setError(error, "failed committing scene file: " + renameError);
                }

                if (targetExists) {
                    std::error_code rmEc;
                    std::filesystem::remove(backupPath, rmEc);
                }
                return true;
            } catch (const std::exception& exception) {
                return setError(error, exception.what());
            }
        }

    } // namespace

    std::string SceneSerializer::toJson(flecs::world& world) {
        return sceneToJson(captureScene(world));
    }

    bool SceneSerializer::fromJson(flecs::world& world, const std::string& json, std::string* error) {
        try {
            restoreScene(world, sceneFromJson(json), false);
            return true;
        } catch (const std::exception& exception) {
            return setError(error, exception.what());
        }
    }

    bool SceneSerializer::saveJson(flecs::world& world, const std::filesystem::path& path, std::string* error) {
        try {
            const std::string payload = toJson(world);
            return writeFileAtomically(path, payload.data(), payload.size(), error);
        } catch (const std::exception& exception) {
            return setError(error, exception.what());
        }
    }

    bool SceneSerializer::loadJson(flecs::world& world, const std::filesystem::path& path, std::string* error) {
        std::ifstream file(path, std::ios::binary);
        if (!file) return setError(error, "cannot open scene: " + path.string());
        std::ostringstream source;
        source << file.rdbuf();
        return fromJson(world, source.str(), error);
    }

    std::vector<unsigned char> SceneSerializer::toBinary(flecs::world& world) {
        return sceneToBinary(captureScene(world));
    }

    bool SceneSerializer::fromBinary(flecs::world& world, const std::vector<unsigned char>& data, std::string* error) {
        try {
            restoreScene(world, sceneFromBinary(data), true);
            return true;
        } catch (const std::exception& exception) {
            return setError(error, exception.what());
        }
    }

    bool SceneSerializer::saveBinary(flecs::world& world, const std::filesystem::path& path, std::string* error) {
        try {
            const auto data = toBinary(world);
            return writeFileAtomically(path, reinterpret_cast<const char*>(data.data()), data.size(), error);
        } catch (const std::exception& exception) {
            return setError(error, exception.what());
        }
    }

    bool SceneSerializer::loadBinary(flecs::world& world, const std::filesystem::path& path, std::string* error) {
        std::ifstream file(path, std::ios::binary);
        if (!file) return setError(error, "cannot open binary scene: " + path.string());
        std::vector<unsigned char> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        return fromBinary(world, data, error);
    }

    void SceneSerializer::clearScene(flecs::world& world) {
        const bool deferred = world.is_deferred();
        if (deferred) world.defer_suspend();
        clearSceneEntities(world);
        if (deferred) world.defer_resume();
    }

} // namespace Levi
