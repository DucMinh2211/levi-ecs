#include "Levi/ComponentRegistry.h"
#include "Levi/Components.h"
#include "Levi/SceneSerializer.h"
#include "Levi/ScriptComponent.h"

#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace {

    struct CustomStats {
        int level = 1;
        std::string title;
    };

    struct PinnedTag {};
    struct FollowsRelation {};

    void registerCustomTypes(flecs::world& world) {
        auto& registry = Levi::getComponentRegistry(world);
        registry.registerComponent({
            "CustomStats",
            [](flecs::query_builder<>& b) { b.with<CustomStats>(); },
            [](flecs::entity e) { return e.has<CustomStats>(); },
            [](flecs::entity e) -> std::optional<Levi::JsonValue> {
                if (const auto* s = e.get<CustomStats>()) {
                    Levi::JsonValue::Object obj;
                    obj["level"] = Levi::JsonValue(s->level);
                    obj["title"] = Levi::JsonValue(s->title);
                    return Levi::JsonValue(std::move(obj));
                }
                return std::nullopt;
            },
            [](flecs::entity e, const Levi::JsonValue& json) {
                e.set<CustomStats>({static_cast<int>(json.at("level").number()), json.at("title").string()});
            },
            [](flecs::entity e, Levi::BinaryWriter& w) {
                const auto* s = e.get<CustomStats>();
                w.writeI32(static_cast<std::int32_t>(s->level));
                w.writeString(s->title);
            },
            [](flecs::entity e, Levi::BinaryReader& r) {
                const int level = static_cast<int>(r.readI32());
                const std::string title = r.readString();
                e.set<CustomStats>({level, title});
            },
        });
        registry.registerTag<PinnedTag>("Pinned");
        registry.registerRelationship<FollowsRelation>("Follows");
    }

    bool verify(flecs::world& world) {
        auto root = world.lookup("Root");
        if (!root || !root.is_alive()) return false;
        auto child = root.lookup("Child");
        if (!child || !child.is_alive() || child.parent() != root) return false;

        // Unusual scene entity names explicitly tagged with SceneEntityTag must survive round-trip.
        const auto lookupRootScene = [&world](const char* name) -> flecs::entity {
            const flecs::entity_t id = ecs_lookup_child(world, 0, name);
            return (id != 0 && ecs_is_alive(world, id)) ? world.entity(id) : flecs::entity::null();
        };
        auto worldNamed = lookupRootScene("World");
        auto dollarNamed = lookupRootScene("$foo");
        auto schemaNamed = lookupRootScene("Health");
        if (!worldNamed || !dollarNamed || !schemaNamed) return false;
        if (!Levi::isSceneEntity(worldNamed) || !Levi::isSceneEntity(dollarNamed) || !Levi::isSceneEntity(schemaNamed))
            return false;

        const auto* position = root.get<Levi::Position2D>();
        const auto* sprite = root.get<Levi::Sprite2D>();
        const auto* collider = child.get<Levi::CircleCollider2D>();
        const auto* rigidBody = child.get<Levi::RigidBody2D>();
        const auto* camera = root.get<Levi::Camera2D>();
        const auto* customStats = root.get<CustomStats>();
        auto schemaEntity = Levi::findScriptSchemaEntity(world, "Health");
        const auto* script = schemaEntity ? child.get<Levi::ScriptComponent>(schemaEntity) : nullptr;

        int unnamedPositions = 0;
        world.each<Levi::Position2D>([&unnamedPositions](flecs::entity entity, Levi::Position2D& value) {
            if (entity.name().length() == 0 && value.x == 3.0f && value.y == 4.0f) ++unnamedPositions;
        });

        return position && position->x == 10.0f && position->y == 20.0f && sprite &&
               sprite->texturePath == "assets/quoted\"name.png" && collider && collider->radius == 12.5f && rigidBody &&
               rigidBody->type == Levi::RigidBodyType2D::Kinematic && rigidBody->linearVelocity.x == 120.0f &&
               rigidBody->gravityScale == 0.25f && rigidBody->sensor && rigidBody->maskBits == 0x0Fu && camera &&
               camera->zoom == 2.0f && camera->active && camera->maxShakeOffset == 20.0f &&
               camera->shakeRemaining == 0.0f && customStats && customStats->level == 9 &&
               customStats->title == "Captain" && root.has<PinnedTag>() && child.has<FollowsRelation>(root) && script &&
               std::get<int>(script->values.at("hp")) == 80 && std::get<bool>(script->values.at("active")) &&
               unnamedPositions == 1;
    }

} // namespace

int main() {
    flecs::world world;
    registerCustomTypes(world);
    Levi::getScriptComponentRegistry(world).registerSchema({"Health", {{"hp", Levi::ScriptFieldType::Int}}});
    auto schema = Levi::ensureScriptSchemaEntity(world, "Health");

    auto root = Levi::markSceneEntity(world.entity("Root"));
    auto child = Levi::markSceneEntity(world.entity("Child").child_of(root));
    auto worldNamed = Levi::markSceneEntity(world.entity());
    worldNamed.set_name("World");
    worldNamed.set<Levi::Position2D>({1.0f, 1.0f});
    auto dollarNamed = Levi::markSceneEntity(world.entity());
    dollarNamed.set_name("$foo");
    dollarNamed.set<Levi::Position2D>({2.0f, 2.0f});
    // A scene entity sharing a Lua schema name ("Health") must coexist with LeviScriptSchemas::Health.
    auto schemaNamed = Levi::markSceneEntity(world.entity());
    schemaNamed.set_name("Health");
    schemaNamed.set<Levi::Position2D>({5.0f, 6.0f});

    root.set<Levi::Position2D>({10.0f, 20.0f});
    root.set<Levi::Sprite2D>({"assets/quoted\"name.png", {32.0f, 48.0f}});
    root.set<CustomStats>({9, "Captain"});
    root.add<PinnedTag>();

    Levi::Camera2D camera;
    camera.zoom = 2.0f;
    camera.maxShakeOffset = 20.0f;
    camera.maxShakeRotation = 4.0f;
    camera.shakeIntensity = 1.0f;
    camera.shakeDuration = 2.0f;
    camera.shakeRemaining = 2.0f;
    root.set<Levi::Camera2D>(camera);

    child.set<Levi::CircleCollider2D>({12.5f, {1.0f, 2.0f}});
    child.add<FollowsRelation>(root);

    Levi::RigidBody2D rigidBody;
    rigidBody.type = Levi::RigidBodyType2D::Kinematic;
    rigidBody.linearVelocity = {120.0f, -40.0f};
    rigidBody.gravityScale = 0.25f;
    rigidBody.sensor = true;
    rigidBody.maskBits = 0x0Fu;
    child.set<Levi::RigidBody2D>(rigidBody);

    Levi::ScriptComponent health;
    health.schemaName = "Health";
    health.values["hp"] = 80;
    health.values["active"] = true;
    child.set<Levi::ScriptComponent>(schema, health);

    Levi::markSceneEntity(world.entity()).set<Levi::Position2D>({3.0f, 4.0f});

    // 1. JSON v2 round-trip (including custom component, tag, relationship, unusual names, Lua script).
    const std::string json = Levi::SceneSerializer::toJson(world);
    if (json.find("levi.scene") == std::string::npos || json.find("CustomStats") == std::string::npos) return 1;
    root.set<Levi::Position2D>({999.0f, 999.0f});
    std::string error;
    if (!Levi::SceneSerializer::fromJson(world, json, &error) || !verify(world)) return 2;

    // 2. Portable Binary v2 (LEVISCN2) round-trip.
    const auto binary = Levi::SceneSerializer::toBinary(world);
    if (binary.size() < 8 || std::memcmp(binary.data(), "LEVISCN2", 8) != 0) return 3;
    world.lookup("Root").destruct();
    if (!Levi::SceneSerializer::fromBinary(world, binary, &error) || !verify(world)) return 4;

    // 3. Unknown component handling in both JSON and Binary v2 (cross-build forward compatibility).
    {
        flecs::world otherWorld;
        // otherWorld intentionally does NOT register CustomStats, Pinned, or Follows.
        if (!Levi::SceneSerializer::fromJson(otherWorld, json, &error)) return 5;
        auto restoredRoot = otherWorld.lookup("Root");
        if (!restoredRoot || !restoredRoot.get<Levi::Position2D>() || restoredRoot.get<Levi::Position2D>()->x != 10.0f)
            return 6;

        if (!Levi::SceneSerializer::fromBinary(otherWorld, binary, &error)) return 7;
        restoredRoot = otherWorld.lookup("Root");
        if (!restoredRoot || !restoredRoot.get<Levi::Position2D>() || restoredRoot.get<Levi::Position2D>()->x != 10.0f)
            return 8;
    }

    // 4. Malformed inputs must fail cleanly without mutating the active scene.
    if (Levi::SceneSerializer::fromJson(world, "{}", &error) || error.empty()) return 9;
    if (!verify(world)) return 10;

    // Truncated binary and trailing-garbage binary must both fail.
    std::vector<unsigned char> truncated(binary.begin(), binary.begin() + 14);
    if (Levi::SceneSerializer::fromBinary(world, truncated, &error)) return 11;
    std::vector<unsigned char> trailing = binary;
    trailing.push_back(0xAA);
    if (Levi::SceneSerializer::fromBinary(world, trailing, &error)) return 12;
    if (!verify(world)) return 13;

    // Unreasonable entity count allocation bomb must be rejected before allocating.
    Levi::BinaryWriter bomb;
    const unsigned char magic[8] = {'L', 'E', 'V', 'I', 'S', 'C', 'N', '2'};
    bomb.writeBytes(magic, 8);
    bomb.writeU32(2u);
    bomb.writeU32(0x7FFFFFFFu);
    if (Levi::SceneSerializer::fromBinary(world, bomb.bytes(), &error)) return 14;

    // 5. Atomic save (JSON & Binary) replaces cleanly without leaving .tmp or .bak files.
    const std::filesystem::path tempDir = std::filesystem::temp_directory_path() / "levi_scene_atomic_test";
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    const std::filesystem::path jsonPath = tempDir / "main.levscene.json";
    const std::filesystem::path binPath = tempDir / "main.levscene.bin";

    if (!Levi::SceneSerializer::saveJson(world, jsonPath, &error)) return 15;
    if (!Levi::SceneSerializer::saveJson(world, jsonPath, &error)) return 16; // Second save tests replace/backup path.
    if (!Levi::SceneSerializer::saveBinary(world, binPath, &error)) return 17;
    if (!Levi::SceneSerializer::saveBinary(world, binPath, &error)) return 18;

    int fileCount = 0;
    for (const auto& entry : std::filesystem::directory_iterator(tempDir)) {
        (void)entry;
        ++fileCount;
    }
    if (fileCount != 2) return 19; // No leftover .tmp or .bak files.

    if (!Levi::SceneSerializer::loadBinary(world, binPath, &error) || !verify(world)) return 20;
    if (!Levi::SceneSerializer::loadJson(world, jsonPath, &error) || !verify(world)) return 21;

    std::filesystem::remove_all(tempDir, ec);
    Levi::getScriptComponentRegistry(world).clear();
    return 0;
}
