#include "astral/core/reflect.hpp"
#include "astral/editor_core/command_stack.hpp"
#include "astral/editor_core/editor_document.hpp"
#include "astral/editor_core/editor_session.hpp"
#include "astral/editor_core/inspector_dom.hpp"
#include "astral/editor_core/pie_controller.hpp"
#include "astral/editor_core/scene_serializer.hpp"
#include "astral/world/components.hpp"

#include "astral_test.hpp"

#include <cstdint>
#include <memory>

namespace {

enum class EdgeSmallEnum : uint8_t {
    Zero = 0,
    One = 1,
};

struct EdgeOorInitialComp {
    int32_t clamped_val = 0; // Deliberately outside [10, 20] by default.
};

struct EdgeTransformRangeComp {
    astral::math::Transform bounded_xform{};
};

struct EdgeSmallEnumComp {
    EdgeSmallEnum kind = EdgeSmallEnum::Zero;
};

struct EdgeUnregRuntimeTag {
    int32_t marker = 7;
};

} // namespace

ASTRAL_REFLECT_ENUM(EdgeSmallEnum, "EdgeSmallEnum", astral::core::EnumEntry{"Zero", 0},
                    astral::core::EnumEntry{"One", 1});

ASTRAL_REFLECT_STRUCT(EdgeOorInitialComp, "EdgeOorInitialComp",
                      ASTRAL_FIELD_ATTR(EdgeOorInitialComp, clamped_val,
                                        astral::core::FieldAttr::range(10.0, 20.0)));

ASTRAL_REFLECT_STRUCT(EdgeTransformRangeComp, "EdgeTransformRangeComp",
                      ASTRAL_FIELD_ATTR(EdgeTransformRangeComp, bounded_xform,
                                        astral::core::FieldAttr::range(0.0, 1.0)));

ASTRAL_REFLECT_STRUCT(EdgeSmallEnumComp, "EdgeSmallEnumComp",
                      ASTRAL_FIELD(EdgeSmallEnumComp, kind));

namespace {

void register_edge_types(astral::core::TypeRegistry& reg) {
    astral::world::register_core_components(reg);
    reg.register_reflected<EdgeSmallEnum>();
    reg.register_reflected<EdgeOorInitialComp>();
    reg.register_reflected<EdgeTransformRangeComp>();
    reg.register_reflected<EdgeSmallEnumComp>();
}

} // namespace

ASTRAL_TEST(editor_core_v2_spawn_delete_rollback_and_noop_coalesce) {
    using namespace astral;
    using namespace astral::editor_core;

    core::TypeRegistry reg;
    register_edge_types(reg);
    EditorDocument doc(reg, "EdgeRollback");

    // Blocking #3: Spawn undo rejected if external child attached afterward.
    auto p = doc.spawn_entity("SpawnedParent").value();
    const world::Entity ext = doc.world().spawn();
    ASTRAL_REQUIRE(doc.world().set_parent(ext, p));
    ASTRAL_CHECK(!doc.undo().ok());
    ASTRAL_CHECK(doc.world().is_alive(p));

    // Blocking #4: Entity with non-reflected runtime component rejects delete before despawn.
    auto rt_ent = doc.spawn_entity("RuntimeAttached").value();
    (void)doc.world().add<EdgeUnregRuntimeTag>(rt_ent, {9});
    ASTRAL_CHECK(!doc.delete_entity(rt_ent).ok());
    ASTRAL_CHECK(doc.world().is_alive(rt_ent));
    ASTRAL_CHECK(doc.world().remove<EdgeUnregRuntimeTag>(rt_ent));

    // Blocking #5 & #7: Out-of-range initial value rolls back/undoes via TrustedRestore; coalescing
    // back to original valid value prunes no-op and stays clean (top-level and inside tx).
    auto oor = doc.spawn_entity("Oor").value();
    ASTRAL_REQUIRE(doc.add_component(oor, "EdgeOorInitialComp").ok());
    ASTRAL_REQUIRE(doc.mark_saved().ok());
    const size_t base_undo = doc.commands().undo_count();

    ASTRAL_REQUIRE(
        doc.set_property(oor, "EdgeOorInitialComp", "clamped_val", core::JsonValue(15)).ok());
    ASTRAL_REQUIRE(doc.undo().ok());
    ASTRAL_CHECK(doc.world().get<EdgeOorInitialComp>(oor)->clamped_val == 0);
    ASTRAL_REQUIRE(
        doc.set_property(oor, "EdgeOorInitialComp", "clamped_val", core::JsonValue(12)).ok());
    ASTRAL_REQUIRE(
        doc.set_property(oor, "EdgeOorInitialComp", "clamped_val", core::JsonValue(18), 88U).ok());
    ASTRAL_REQUIRE(
        doc.set_property(oor, "EdgeOorInitialComp", "clamped_val", core::JsonValue(12), 88U).ok());
    ASTRAL_CHECK(doc.commands().undo_count() == base_undo + 1U);
    ASTRAL_REQUIRE(doc.undo().ok());
    ASTRAL_CHECK(doc.world().get<EdgeOorInitialComp>(oor)->clamped_val == 0);
    ASTRAL_CHECK(!doc.is_dirty());

    doc.begin_transaction("OorTx");
    ASTRAL_REQUIRE(
        doc.set_property(oor, "EdgeOorInitialComp", "clamped_val", core::JsonValue(15), 89U).ok());
    ASTRAL_REQUIRE(doc.rollback_transaction().ok());
    ASTRAL_CHECK(doc.world().get<EdgeOorInitialComp>(oor)->clamped_val == 0);
    ASTRAL_CHECK(!doc.is_dirty());

    doc.begin_transaction("NoopMergeTx");
    ASTRAL_REQUIRE(
        doc.set_property(oor, "EdgeOorInitialComp", "clamped_val", core::JsonValue(12)).ok());
    ASTRAL_REQUIRE(doc.commit_transaction().ok());
    ASTRAL_REQUIRE(doc.mark_saved().ok());
    doc.begin_transaction("MergeBackTo12");
    ASTRAL_REQUIRE(
        doc.set_property(oor, "EdgeOorInitialComp", "clamped_val", core::JsonValue(18), 90U).ok());
    ASTRAL_REQUIRE(
        doc.set_property(oor, "EdgeOorInitialComp", "clamped_val", core::JsonValue(12), 90U).ok());
    ASTRAL_REQUIRE(doc.commit_transaction().ok());
    ASTRAL_CHECK(!doc.is_dirty());
}

ASTRAL_TEST(editor_core_v2_failed_rollback_stays_dirty) {
    using namespace astral;
    using namespace astral::editor_core;

    core::TypeRegistry reg;
    register_edge_types(reg);
    struct FailRevertTxCmd final : IEditorCommand {
        [[nodiscard]] std::string_view label() const noexcept override { return "FailRevert"; }
        core::Result<void> apply(world::World&, const core::TypeRegistry&) override {
            return core::Result<void>::success();
        }
        core::Result<void> revert(world::World&, const core::TypeRegistry&) override {
            return core::Error::make(core::ErrorCode::InternalError, "Injected fail");
        }
    };
    CommandStack st;
    world::World w;
    st.begin_transaction("StickyDirtyOnFail");
    ASTRAL_REQUIRE(st.execute(std::make_unique<FailRevertTxCmd>(), w, reg).ok());
    world::Entity dummy{};
    ASTRAL_REQUIRE(st.execute(make_spawn_entity_command("A", {}, &dummy), w, reg).ok());
    ASTRAL_CHECK(!st.rollback_transaction(w, reg).ok());
    ASTRAL_CHECK(st.in_transaction());
    ASTRAL_CHECK(!w.is_alive(dummy));
    st.clear(w);
}

ASTRAL_TEST(editor_core_v2_transform_range_binary_enum_and_siblings) {
    using namespace astral;
    using namespace astral::editor_core;

    core::TypeRegistry reg;
    register_edge_types(reg);
    EditorDocument doc(reg, "TransformEnumSib");

    // Blocking #8: Transform subpath preserves HasRange in both write and InspectorDom.
    auto t = doc.spawn_entity("BoundedTf").value();
    ASTRAL_REQUIRE(doc.add_component(t, "EdgeTransformRangeComp").ok());
    ASTRAL_CHECK(!doc.set_property(t, "EdgeTransformRangeComp", "bounded_xform.position.x",
                                   core::JsonValue(2.0))
                      .ok());
    ASTRAL_REQUIRE(doc.set_property(t, "EdgeTransformRangeComp", "bounded_xform.position.x",
                                    core::JsonValue(0.5))
                       .ok());
    doc.select(std::span<const world::Entity>(&t, 1U));
    InspectorDom dom = doc.build_inspector();
    const PropertyNode* pos_n = dom.find_by_path("EdgeTransformRangeComp.bounded_xform.position");
    ASTRAL_REQUIRE(pos_n != nullptr);
    ASTRAL_CHECK(core::has_flag(pos_n->attr.flags, core::FieldAttrFlags::HasRange));

    // Blocking #10 & #11: Binary enum 256 rejected; sibling order [B, A] with A.idx < B.idx kept.
    world::World ord_src;
    const world::Entity parent = ord_src.spawn();
    const world::Entity ch_a = ord_src.spawn();
    const world::Entity ch_b = ord_src.spawn();
    ASTRAL_CHECK(ch_a.index < ch_b.index);
    ASTRAL_CHECK(ord_src.set_parent(ch_b, parent));
    ASTRAL_CHECK(ord_src.set_parent(ch_a, parent));
    (void)ord_src.add<EdgeSmallEnumComp>(parent, {EdgeSmallEnum::One});

    auto json_res = serialize_world_json(ord_src, reg);
    auto bin_res = serialize_world_binary(ord_src, reg);
    ASTRAL_REQUIRE(json_res.ok() && bin_res.ok());

    world::World json_dst;
    world::World bin_dst;
    ASTRAL_REQUIRE(deserialize_world_json(json_res.value(), json_dst, reg).ok());
    ASTRAL_REQUIRE(deserialize_world_binary(bin_res.value(), bin_dst, reg).ok());
    const auto* jc = json_dst.get<world::Children>(parent);
    const auto* bc = bin_dst.get<world::Children>(parent);
    ASTRAL_REQUIRE(jc != nullptr && jc->list.size() == 2U && bc != nullptr &&
                   bc->list.size() == 2U);
    ASTRAL_CHECK(jc->list[0] == ch_b && jc->list[1] == ch_a);
    ASTRAL_CHECK(bc->list[0] == ch_b && bc->list[1] == ch_a);

    // Mutate serialized EdgeSmallEnumComp enum value (after payload_len=16 + 8-byte header) to 256.
    std::vector<uint8_t> bad_bin = bin_res.value();
    const std::string_view marker = "EdgeSmallEnumComp";
    bool patched = false;
    for (size_t i = 0U; i + marker.size() + 20U <= bad_bin.size(); ++i) {
        if (std::string_view(reinterpret_cast<const char*>(bad_bin.data() + i), marker.size()) ==
            marker) {
            const size_t val_off = i + marker.size() + 12U; // 4B payload_len + 4B magic + 4B ver
            bad_bin[val_off] = 0U;
            bad_bin[val_off + 1U] = 1U; // 256 little-endian
            patched = true;
            break;
        }
    }
    ASTRAL_REQUIRE(patched);
    world::World enum_w;
    ASTRAL_CHECK(!deserialize_world_binary(bad_bin, enum_w, reg).ok());

    // Blocking #9: Retired slot 1 in empty destination fails atomically before touching slot 0.
    world::World retired_dst;
    ASTRAL_REQUIRE(retired_dst.spawn_at_exact(world::Entity{1U, 1U}));
    ASTRAL_CHECK(retired_dst.despawn(world::Entity{1U, 1U}));
    ASTRAL_CHECK(!deserialize_world_binary(bin_res.value(), retired_dst, reg).ok());
    ASTRAL_CHECK(!deserialize_world_json(json_res.value(), retired_dst, reg).ok());
    ASTRAL_CHECK(retired_dst.entity_count() == 0U);
}

ASTRAL_TEST(editor_core_v2_session_pie_callback_and_selection) {
    using namespace astral;
    using namespace astral::editor_core;

    // Blocking #12 & NOTE #4: PiE blocks set_active_document; self-span doc.select works safely.
    EditorSession sess;
    const size_t doc1 = sess.create_document("DocB");
    ASTRAL_CHECK(sess.set_active_document(0U));
    auto ent = sess.active_document()->spawn_entity("SelfSel").value();
    sess.active_document()->select(std::span<const world::Entity>(&ent, 1U));
    sess.active_document()->select(sess.active_document()->selection());
    ASTRAL_REQUIRE(sess.active_document()->selection().size() == 1U);
    ASTRAL_CHECK(sess.active_document()->selection()[0] == ent);

    ASTRAL_REQUIRE(sess.pie().start(sess.active_document()->world(), sess.registry()).ok());
    ASTRAL_CHECK(!sess.set_active_document(doc1));
    sess.pie().stop();
    ASTRAL_CHECK(sess.set_active_document(doc1));

    // Blocking #13: Clearing callback mid-step keeps its captures alive until return.
    auto alive_val = std::make_shared<int>(41);
    sess.pie().set_step_callback([&sess, alive_val](world::World&, double) {
        sess.pie().set_step_callback({});
        *alive_val += 1;
    });
    ASTRAL_REQUIRE(sess.pie().start(sess.active_document()->world(), sess.registry()).ok());
    ASTRAL_REQUIRE(sess.pie().step(0.016, 2U).ok());
    ASTRAL_CHECK(*alive_val == 42);
    sess.pie().stop();

    // NOTE #1: RFC 6902 test handles 1 == 1.0 accurately while rejecting 2^53+1 == 2^53.
    const auto base = core::parse_json(R"({"n":1,"big":9007199254740993})").value();
    const auto eq_ok = core::parse_json(R"([{"op":"test","path":"/n","value":1.0}])").value();
    const auto eq_bad =
        core::parse_json(R"([{"op":"test","path":"/big","value":9007199254740992.0}])").value();
    ASTRAL_CHECK(apply_rfc6902_diff(base, eq_ok).ok());
    ASTRAL_CHECK(!apply_rfc6902_diff(base, eq_bad).ok());
}
