#pragma once

#include "Components.h"
#include "ScriptComponent.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <flecs.h>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

namespace Levi {

    // Explicit ownership marker for scene entities. Tagged entities remain visible
    // in the hierarchy and scene persistence regardless of their name (including
    // names such as "World", "$foo", or a Lua schema name).
    struct SceneEntityTag {};

    inline flecs::entity markSceneEntity(flecs::entity entity) {
        if (entity && entity.is_alive()) {
            entity.add<SceneEntityTag>();
        }
        return entity;
    }

    // Minimal value-type JSON representation shared by ComponentRegistry codecs
    // and SceneSerializer.
    struct JsonValue {
        using Object = std::map<std::string, JsonValue>;
        using Array = std::vector<JsonValue>;
        std::variant<std::nullptr_t, bool, double, std::string, Array, Object> value = nullptr;

        JsonValue() = default;
        JsonValue(std::nullptr_t) : value(nullptr) {}
        JsonValue(bool v) : value(v) {}
        JsonValue(int v) : value(static_cast<double>(v)) {}
        JsonValue(std::uint32_t v) : value(static_cast<double>(v)) {}
        JsonValue(float v) : value(static_cast<double>(v)) {}
        JsonValue(double v) : value(v) {}
        JsonValue(std::string v) : value(std::move(v)) {}
        JsonValue(const char* v) : value(std::string(v ? v : "")) {}
        JsonValue(Array v) : value(std::move(v)) {}
        JsonValue(Object v) : value(std::move(v)) {}

        bool isNull() const { return std::holds_alternative<std::nullptr_t>(value); }
        bool isBool() const { return std::holds_alternative<bool>(value); }
        bool isNumber() const { return std::holds_alternative<double>(value); }
        bool isString() const { return std::holds_alternative<std::string>(value); }
        bool isArray() const { return std::holds_alternative<Array>(value); }
        bool isObject() const { return std::holds_alternative<Object>(value); }

        bool boolean() const { return std::get<bool>(value); }
        double number() const { return std::get<double>(value); }
        const std::string& string() const { return std::get<std::string>(value); }
        const Array& array() const { return std::get<Array>(value); }
        const Object& object() const { return std::get<Object>(value); }
        const JsonValue& at(const std::string& key) const { return object().at(key); }
    };

    // Portable little-endian binary writer/reader with explicit allocation limits.
    class BinaryWriter {
    public:
        static constexpr std::size_t MaxStringBytes = 16u * 1024u * 1024u;

        void writeU8(std::uint8_t value) { buffer_.push_back(value); }

        void writeBool(bool value) { writeU8(value ? 1u : 0u); }

        void writeU32(std::uint32_t value) {
            buffer_.push_back(static_cast<unsigned char>(value & 0xFFu));
            buffer_.push_back(static_cast<unsigned char>((value >> 8u) & 0xFFu));
            buffer_.push_back(static_cast<unsigned char>((value >> 16u) & 0xFFu));
            buffer_.push_back(static_cast<unsigned char>((value >> 24u) & 0xFFu));
        }

        void writeI32(std::int32_t value) { writeU32(static_cast<std::uint32_t>(value)); }

        void writeF32(float value) {
            static_assert(sizeof(float) == sizeof(std::uint32_t), "IEEE-754 32-bit float required");
            std::uint32_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            writeU32(bits);
        }

        void writeString(const std::string& text) {
            if (text.size() > MaxStringBytes) throw std::runtime_error("binary string exceeds size limit");
            writeU32(static_cast<std::uint32_t>(text.size()));
            buffer_.insert(buffer_.end(), text.begin(), text.end());
        }

        void writeBytes(const unsigned char* data, std::size_t size) {
            buffer_.insert(buffer_.end(), data, data + size);
        }

        const std::vector<unsigned char>& bytes() const { return buffer_; }
        std::vector<unsigned char> takeBytes() { return std::move(buffer_); }

    private:
        std::vector<unsigned char> buffer_;
    };

    class BinaryReader {
    public:
        static constexpr std::size_t MaxStringBytes = 16u * 1024u * 1024u;

        BinaryReader(const unsigned char* data, std::size_t size) : data_(data), size_(size) {}
        explicit BinaryReader(const std::vector<unsigned char>& buffer) : data_(buffer.data()), size_(buffer.size()) {}

        std::uint8_t readU8() {
            require(1);
            return data_[position_++];
        }

        bool readBool() {
            const std::uint8_t value = readU8();
            if (value > 1u) throw std::runtime_error("invalid binary boolean value");
            return value != 0u;
        }

        std::uint32_t readU32() {
            require(4);
            const std::uint32_t value = static_cast<std::uint32_t>(data_[position_]) |
                                        (static_cast<std::uint32_t>(data_[position_ + 1]) << 8u) |
                                        (static_cast<std::uint32_t>(data_[position_ + 2]) << 16u) |
                                        (static_cast<std::uint32_t>(data_[position_ + 3]) << 24u);
            position_ += 4;
            return value;
        }

        std::int32_t readI32() { return static_cast<std::int32_t>(readU32()); }

        float readF32() {
            const std::uint32_t bits = readU32();
            float value = 0.0f;
            std::memcpy(&value, &bits, sizeof(value));
            return value;
        }

        std::string readString() {
            const std::uint32_t length = readU32();
            if (length > MaxStringBytes) throw std::runtime_error("binary string exceeds size limit");
            require(length);
            std::string value(reinterpret_cast<const char*>(data_ + position_), length);
            position_ += length;
            return value;
        }

        std::vector<unsigned char> readBytes(std::size_t count, std::size_t maxAllowed) {
            if (count > maxAllowed) throw std::runtime_error("binary payload exceeds size limit");
            require(count);
            std::vector<unsigned char> out(data_ + position_, data_ + position_ + count);
            position_ += count;
            return out;
        }

        void skip(std::size_t count, std::size_t maxAllowed) {
            if (count > maxAllowed) throw std::runtime_error("binary skip exceeds size limit");
            require(count);
            position_ += count;
        }

        bool eof() const { return position_ == size_; }
        std::size_t remaining() const { return size_ - position_; }

    private:
        void require(std::size_t count) const {
            if (count > size_ - position_) throw std::runtime_error("truncated binary scene");
        }

        const unsigned char* data_ = nullptr;
        std::size_t size_ = 0;
        std::size_t position_ = 0;
    };

    struct ComponentCodec {
        std::string name;
        std::function<void(flecs::query_builder<>&)> addToQuery;
        std::function<bool(flecs::entity)> has;
        std::function<std::optional<JsonValue>(flecs::entity)> serializeJson;
        std::function<void(flecs::entity, const JsonValue&)> deserializeJson;
        std::function<void(flecs::entity, BinaryWriter&)> serializeBinary;
        std::function<void(flecs::entity, BinaryReader&)> deserializeBinary;
    };

    struct TagMetadata {
        std::string name;
        std::function<bool(flecs::entity)> has;
        std::function<void(flecs::entity)> add;
    };

    struct RelationshipMetadata {
        std::string name;
        std::function<flecs::entity_t(flecs::world&)> relationId;
    };

    class ComponentRegistry {
    public:
        ComponentRegistry() = default;

        static void registerBuiltins(ComponentRegistry& registry);

        void registerComponent(ComponentCodec codec);
        const ComponentCodec* findComponent(const std::string& name) const;
        const std::vector<ComponentCodec>& components() const { return components_; }

        template <typename Tag> void registerTag(std::string name) {
            TagMetadata meta;
            meta.name = std::move(name);
            meta.has = [](flecs::entity e) { return e.has<Tag>(); };
            meta.add = [](flecs::entity e) { e.add<Tag>(); };
            registerTagMetadata(std::move(meta));
        }

        template <typename Relation> void registerRelationship(std::string name) {
            RelationshipMetadata meta;
            meta.name = std::move(name);
            meta.relationId = [](flecs::world& w) { return w.component<Relation>().id(); };
            registerRelationshipMetadata(std::move(meta));
        }

        const TagMetadata* findTag(const std::string& name) const;
        const std::vector<TagMetadata>& tags() const { return tags_; }

        const RelationshipMetadata* findRelationship(const std::string& name) const;
        const std::vector<RelationshipMetadata>& relationships() const { return relationships_; }

    private:
        void registerTagMetadata(TagMetadata meta);
        void registerRelationshipMetadata(RelationshipMetadata meta);

        std::vector<ComponentCodec> components_;
        std::vector<TagMetadata> tags_;
        std::vector<RelationshipMetadata> relationships_;
    };

    // World-scoped ComponentRegistry accessor; automatically registers built-in
    // Levi components on first access for each Flecs world.
    ComponentRegistry& getComponentRegistry(flecs::world& world);
    const ComponentRegistry* tryGetComponentRegistry(const flecs::world& world);

    // Unified scene-entity predicate used by SceneSerializer and SceneHierarchy.
    bool isSceneEntity(flecs::entity entity);

} // namespace Levi
