#include "astral/core/reflect.hpp"
#include "astral/editor_core/command_stack.hpp"
#include "astral/editor_core/editor_document.hpp"
#include "astral/editor_core/inspector_dom.hpp"
#include "astral/editor_core/pie_controller.hpp"
#include "astral/editor_core/scene_serializer.hpp"
#include "astral/world/components.hpp"

#include "astral_test.hpp"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

namespace {

enum class V3U64Enum : uint64_t {
    Zero = 0ULL,
    HighBit = (1ULL << 63U),
};

struct V3U64EnumComp {
    V3U64Enum flags = V3U64Enum::Zero;
};

struct V3UnreflectedComp {
    int32_t value = 1;
};

class HookFailCmd final : public astral::editor_core::IEditorCommand {
public:
    HookFailCmd(bool* fail_apply, bool* fail_revert)
        : fail_apply_(fail_apply), fail_revert_(fail_revert) {}

    [[nodiscard]] std::string_view label() const noexcept override { return "HookFail"; }

    [[nodiscard]] astral::core::Result<void> apply(astral::world::World&,
                                                   const astral::core::TypeRegistry&) override {
        if (fail_apply_ && *fail_apply_) {
            return astral::core::Error::make(astral::core::ErrorCode::InvalidArgument, "fail");
        }
        return astral::core::Result<void>::success();
    }

    [[nodiscard]] astral::core::Result<void> revert(astral::world::World&,
                                                    const astral::core::TypeRegistry&) override {
        if (fail_revert_ && *fail_revert_) {
            return astral::core::Error::make(astral::core::ErrorCode::InvalidArgument, "fail");
        }
        return astral::core::Result<void>::success();
    }

private:
    bool* fail_apply_ = nullptr;
    bool* fail_revert_ = nullptr;
};

void register_v3_types(astral::core::TypeRegistry& reg) {
    astral::world::register_core_components(reg);
    reg.register_reflected<V3U64Enum>();
    reg.register_reflected<V3U64EnumComp>();
}

[[nodiscard]] std::string read_text_file(const std::string& path) {
    std::ifstream ifs{path, std::ios::binary};
    return std::string(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
}

} // namespace

ASTRAL_REFLECT_ENUM(V3U64Enum, "V3U64Enum", astral::core::EnumEntry{"Zero", 0},
                    astral::core::EnumEntry{"HighBit", static_cast<int64_t>(1ULL << 63U)});

ASTRAL_REFLECT_STRUCT(V3U64EnumComp, "V3U64EnumComp", ASTRAL_FIELD(V3U64EnumComp, flags));

ASTRAL_TEST(editor_core_v3_layout_lossless_u64_enum_and_atomic_hook_load) {
    using namespace astral;
    using namespace astral::editor_core;

    core::TypeRegistry reg;
    register_v3_types(reg);

    // Blocking #1: Dynamic component sharing reflected name/id with wrong size is rejected.
    world::World bad_w;
    world::ComponentMeta bad_meta{};
    bad_meta.type_id = core::TypeTraits<V3U64EnumComp>::kId;
    bad_meta.name = "V3U64EnumComp";
    bad_meta.size = 1U;
    bad_meta.alignment = 1U;
    bad_meta.is_trivially_relocatable = true;
    const world::ComponentId bad_cid = bad_w.register_dynamic_component(std::move(bad_meta));
    ASTRAL_REQUIRE(bad_cid != world::kInvalidComponentId);
    const world::Entity bad_e = bad_w.spawn();
    ASTRAL_REQUIRE(bad_w.add_raw(bad_e, bad_cid, nullptr) != nullptr);
    ASTRAL_CHECK(!serialize_world_json(bad_w, reg).ok());
    ASTRAL_CHECK(!serialize_world_binary(bad_w, reg).ok());
    const InspectorDom bad_dom =
        build_inspector_dom(bad_w, reg, std::span<const world::Entity>(&bad_e, 1U));
    ASTRAL_CHECK(bad_dom.nodes.empty());

    // Blocking #3: Unreflected runtime component rejects save and PiE start.
    EditorDocument unref_doc(reg, "UnrefDoc");
    const auto ue = unref_doc.spawn_entity("UnrefEnt").value();
    ASTRAL_REQUIRE(unref_doc.world().add<V3UnreflectedComp>(ue, {7}) != nullptr);
    ASTRAL_CHECK(!unref_doc.save_to_json().ok());
    const std::string blocked_path = "test_v3_blocked_save.json";
    std::filesystem::remove(blocked_path);
    ASTRAL_CHECK(!unref_doc.save_to_file(blocked_path).ok());
    ASTRAL_CHECK(!std::filesystem::exists(blocked_path));
    PieController pie;
    ASTRAL_CHECK(!pie.start(unref_doc.world(), reg).ok());
    ASTRAL_CHECK(pie.state() == PieState::Edit);

    // Blocking #4: Unsigned 64-bit enum bit-63 survives set_property, JSON, binary, and delete
    // undo.
    EditorDocument enum_doc(reg, "U64EnumDoc");
    const auto ee = enum_doc.spawn_entity("EnumEnt").value();
    ASTRAL_REQUIRE(enum_doc.add_component(ee, "V3U64EnumComp").ok());
    ASTRAL_CHECK(
        !enum_doc.set_property(ee, "V3U64EnumComp", "flags", core::JsonValue("Bogus")).ok());
    ASTRAL_REQUIRE(
        enum_doc.set_property(ee, "V3U64EnumComp", "flags", core::JsonValue("HighBit")).ok());
    ASTRAL_CHECK(enum_doc.world().get<V3U64EnumComp>(ee)->flags == V3U64Enum::HighBit);

    const auto enum_json = enum_doc.save_to_json();
    const auto enum_bin = serialize_world_binary(enum_doc.world(), reg);
    ASTRAL_REQUIRE(enum_json.ok() && enum_bin.ok());
    world::World reloaded_json;
    world::World reloaded_bin;
    ASTRAL_REQUIRE(deserialize_world_json(enum_json.value(), reloaded_json, reg).ok());
    ASTRAL_REQUIRE(deserialize_world_binary(enum_bin.value(), reloaded_bin, reg).ok());
    ASTRAL_CHECK(reloaded_json.get<V3U64EnumComp>(ee)->flags == V3U64Enum::HighBit);
    ASTRAL_CHECK(reloaded_bin.get<V3U64EnumComp>(ee)->flags == V3U64Enum::HighBit);
    ASTRAL_REQUIRE(enum_doc.delete_entity(ee).ok());
    ASTRAL_REQUIRE(enum_doc.undo().ok());
    ASTRAL_CHECK(enum_doc.world().get<V3U64EnumComp>(ee)->flags == V3U64Enum::HighBit);

    // Blocking #2 / #5: Destination on_add hook rejecting Name rolls back without resetting
    // generations, so escaped EntityRefs never alias future entities.
    world::World hook_src;
    const world::Entity hs = hook_src.spawn();
    ASTRAL_REQUIRE(hook_src.add<world::Name>(hs, {"HookTarget"}) != nullptr);
    const auto hs_json = serialize_world_json(hook_src, reg);
    const auto hs_bin = serialize_world_binary(hook_src, reg);
    ASTRAL_REQUIRE(hs_json.ok() && hs_bin.ok());

    struct HookState {
        bool reject = true;
        world::EntityRef escaped{};
    } hst;
    world::World hook_dst;
    hook_dst.set_hooks<world::Name>(world::ComponentHooks{
        .on_add =
            [](world::World& w, world::Entity e, void*, void* user) {
                auto* s = static_cast<HookState*>(user);
                if (s->reject) {
                    s->escaped = w.make_ref(e);
                    (void)w.remove<world::Name>(e);
                }
            },
        .user_data = &hst,
    });
    ASTRAL_CHECK(!deserialize_world_binary(hs_bin.value(), hook_dst, reg).ok());
    ASTRAL_CHECK(hook_dst.entity_count() == 0U);
    ASTRAL_CHECK(!hook_dst.is_valid_ref(hst.escaped));
    const world::Entity next_e = hook_dst.spawn();
    ASTRAL_CHECK(next_e.generation > hst.escaped.entity.generation);
    ASTRAL_CHECK(!hook_dst.is_valid_ref(hst.escaped));

    world::World hook_dst_clean;
    ASTRAL_REQUIRE(deserialize_world_json(hs_json.value(), hook_dst_clean, reg).ok());
    ASTRAL_CHECK(hook_dst_clean.get<world::Name>(hs)->value == "HookTarget");
}

ASTRAL_TEST(editor_core_v3_recovery_world_xform_patch_and_atomic_save) {
    using namespace astral;
    using namespace astral::editor_core;

    core::TypeRegistry reg;
    register_v3_types(reg);

    // Blocking #6: Failed CompoundCommand compensation sets needs_recovery() + dirty lock.
    EditorDocument rec_doc(reg, "RecDoc");
    ASTRAL_REQUIRE(rec_doc.mark_saved().ok());
    bool c1_fail_revert = false;
    bool c2_fail_apply = false;
    rec_doc.commands().begin_transaction("FailComp");
    ASTRAL_REQUIRE(
        rec_doc.commands()
            .execute(std::make_unique<HookFailCmd>(nullptr, &c1_fail_revert), rec_doc.world(), reg)
            .ok());
    ASTRAL_REQUIRE(
        rec_doc.commands()
            .execute(std::make_unique<HookFailCmd>(&c2_fail_apply, nullptr), rec_doc.world(), reg)
            .ok());
    ASTRAL_REQUIRE(rec_doc.commands().commit_transaction(rec_doc.world()).ok());
    ASTRAL_REQUIRE(rec_doc.mark_saved().ok());
    ASTRAL_CHECK(!rec_doc.is_dirty());
    c1_fail_revert = true;
    c2_fail_apply = true;
    ASTRAL_CHECK(!rec_doc.undo().ok());
    ASTRAL_CHECK(rec_doc.commands().needs_recovery());
    ASTRAL_CHECK(rec_doc.is_dirty());
    ASTRAL_CHECK(!rec_doc.commands().can_undo() && !rec_doc.commands().can_redo());
    ASTRAL_CHECK(!rec_doc.spawn_entity("BlockedByRecovery").ok());
    rec_doc.commands().clear(rec_doc.world());
    ASTRAL_CHECK(!rec_doc.commands().needs_recovery());

    // Blocking #7: Removing LocalTransform removes WorldTransform; Undo restores both.
    EditorDocument tf_doc(reg, "TransformDoc");
    const auto parent = tf_doc.spawn_entity("Parent").value();
    const auto child = tf_doc.spawn_entity("Child").value();
    ASTRAL_REQUIRE(tf_doc.reparent(child, parent).ok());
    ASTRAL_REQUIRE(
        tf_doc.set_property(parent, "LocalTransform", "value.position.x", core::JsonValue(10.0))
            .ok());
    tf_doc.world().propagate_transforms();
    ASTRAL_REQUIRE(tf_doc.world().has<world::WorldTransform>(child));
    ASTRAL_CHECK(std::abs(tf_doc.world().get<world::WorldTransform>(child)->matrix.cols[3].x -
                          10.0f) < 1e-4f);

    ASTRAL_REQUIRE(tf_doc.remove_component(child, "LocalTransform").ok());
    ASTRAL_CHECK(!tf_doc.world().has<world::LocalTransform>(child));
    ASTRAL_CHECK(!tf_doc.world().has<world::WorldTransform>(child));
    ASTRAL_REQUIRE(tf_doc.undo().ok());
    ASTRAL_CHECK(tf_doc.world().has<world::LocalTransform>(child));
    ASTRAL_CHECK(tf_doc.world().has<world::WorldTransform>(child));
    tf_doc.world().propagate_transforms();
    ASTRAL_CHECK(std::abs(tf_doc.world().get<world::WorldTransform>(child)->matrix.cols[3].x -
                          10.0f) < 1e-4f);

    // NOTE #2: Unknown keys in Transform object JSON are rejected.
    core::JsonValue::Array vec3_arr{core::JsonValue(1.0), core::JsonValue(0.0),
                                    core::JsonValue(0.0)};
    ASTRAL_CHECK(!tf_doc
                      .set_property(parent, "LocalTransform", "value",
                                    core::JsonValue(core::JsonValue::Object{{"positon", vec3_arr}}))
                      .ok());

    // NOTE #3: RFC 6902 move & copy succeed and move into proper prefix fails.
    const auto pbase = core::parse_json(R"({"a":{"k":7},"arr":[1,2]})").value();
    const auto p_ok = core::parse_json(R"([{"op":"copy","from":"/a/k","path":"/arr/1"},)"
                                       R"({"op":"move","from":"/a/k","path":"/moved"}])")
                          .value();
    const auto p_bad = core::parse_json(R"([{"op":"move","from":"/a","path":"/a/sub"}])").value();
    const auto patched = apply_rfc6902_diff(pbase, p_ok);
    ASTRAL_REQUIRE(patched.ok());
    ASTRAL_CHECK(patched.value().find("moved")->as_int() == 7);
    const auto* arr_val = patched.value().find("arr");
    const auto* arr = arr_val ? arr_val->as_array() : nullptr;
    ASTRAL_REQUIRE(arr != nullptr && arr->size() >= 2U);
    ASTRAL_CHECK((*arr)[1].as_int() == 7);
    ASTRAL_CHECK(!apply_rfc6902_diff(pbase, p_bad).ok());

    // Blocking #10: Atomic save_to_file creates, overwrites, and removes temp file cleanly.
    const std::string save_path = "test_v3_atomic_save.json";
    std::filesystem::remove(save_path);
    ASTRAL_REQUIRE(tf_doc.save_to_file(save_path).ok());
    ASTRAL_REQUIRE(tf_doc.set_property(child, "Name", "value", core::JsonValue("Renamed")).ok());
    ASTRAL_REQUIRE(tf_doc.save_to_file(save_path).ok());
    ASTRAL_CHECK(!std::filesystem::exists(save_path + ".astral_tmp"));
    const std::string content = read_text_file(save_path);
    std::filesystem::remove(save_path);
    const auto parsed_file = core::parse_json(content);
    ASTRAL_REQUIRE(parsed_file.ok());
    ASTRAL_CHECK(content.find("Renamed") != std::string::npos);
}
