#include "astral/core/asset_id.hpp"
#include "astral/core/reflect.hpp"
#include "astral/editor_core/command_stack.hpp"
#include "astral/editor_core/editor_document.hpp"
#include "astral/editor_core/editor_session.hpp"
#include "astral/editor_core/inspector_dom.hpp"
#include "astral/editor_core/pie_controller.hpp"
#include "astral/editor_core/scene_serializer.hpp"
#include "astral/world/components.hpp"

#include "astral_test.hpp"

#include <cmath>
#include <cstdio>
#include <limits>

namespace {

enum class TestBumperMode : uint8_t {
    Idle = 0,
    Charged = 1,
    Super = 2,
};

struct TestBumperConfig {
    float power = 10.0f;
    astral::math::Color tint{1.0f, 0.5f, 0.1f, 1.0f};
    astral::core::AssetId mesh_asset{};
    TestBumperMode mode = TestBumperMode::Idle;
    int32_t read_only_id = 77;
};

struct TestRangeVecConfig {
    astral::math::Vec3 bounded_offset{0.0f, 0.0f, 0.0f};
};

struct UnregisteredInner {
    int32_t x = 1;
};

struct BrokenOuterConfig {
    UnregisteredInner inner{};
};

} // namespace

ASTRAL_REFLECT_ENUM(TestBumperMode, "TestBumperMode", astral::core::EnumEntry{"Idle", 0},
                    astral::core::EnumEntry{"Charged", 1}, astral::core::EnumEntry{"Super", 2});

ASTRAL_REFLECT_STRUCT(
    TestBumperConfig, "TestBumperConfig",
    ASTRAL_FIELD_ATTR(TestBumperConfig, power, astral::core::FieldAttr::range(0.0, 100.0)),
    ASTRAL_FIELD_ATTR(TestBumperConfig, tint, astral::core::FieldAttr::color()),
    ASTRAL_FIELD_ATTR(TestBumperConfig, mesh_asset, astral::core::FieldAttr::asset_ref()),
    ASTRAL_FIELD(TestBumperConfig, mode),
    ASTRAL_FIELD_ATTR(TestBumperConfig, read_only_id, astral::core::FieldAttr::read_only()));

ASTRAL_REFLECT_STRUCT(TestRangeVecConfig, "TestRangeVecConfig",
                      ASTRAL_FIELD_ATTR(TestRangeVecConfig, bounded_offset,
                                        astral::core::FieldAttr::range(0.0, 1.0)));

ASTRAL_REFLECT_STRUCT(UnregisteredInner, "UnregisteredInner", ASTRAL_FIELD(UnregisteredInner, x));

ASTRAL_REFLECT_STRUCT(BrokenOuterConfig, "BrokenOuterConfig",
                      ASTRAL_FIELD(BrokenOuterConfig, inner));

namespace {

void register_test_types(astral::core::TypeRegistry& reg) {
    astral::world::register_core_components(reg);
    reg.register_reflected<TestBumperMode>();
    reg.register_reflected<TestBumperConfig>();
    reg.register_reflected<TestRangeVecConfig>();
    reg.register_reflected<BrokenOuterConfig>();
}

} // namespace

ASTRAL_TEST(editor_core_handle_preserving_subtree_delete_undo_redo) {
    using namespace astral;
    using namespace astral::editor_core;

    core::TypeRegistry reg;
    register_test_types(reg);
    EditorDocument doc(reg, "HierarchyTest");

    auto gp = doc.spawn_entity("Grandparent");
    auto pa = doc.spawn_entity("Parent", gp.value());
    auto ch = doc.spawn_entity("Child", pa.value());
    ASTRAL_REQUIRE(gp.ok() && pa.ok() && ch.ok());

    ASTRAL_REQUIRE(doc.set_property(gp.value(), "LocalTransform", "value.position",
                                    core::JsonValue(core::JsonValue::Array{10.0, 0.0, 0.0}))
                       .ok());
    ASTRAL_REQUIRE(doc.set_property(ch.value(), "LocalTransform", "value.position",
                                    core::JsonValue(core::JsonValue::Array{2.0, 3.0, 4.0}))
                       .ok());
    ASTRAL_REQUIRE(doc.add_component(ch.value(), "TestBumperConfig").ok());
    ASTRAL_REQUIRE(
        doc.set_property(ch.value(), "TestBumperConfig", "mode", core::JsonValue("Super")).ok());

    ASTRAL_REQUIRE(doc.delete_entity(gp.value()).ok());
    ASTRAL_CHECK(!doc.world().is_alive(gp.value()));
    ASTRAL_CHECK(!doc.world().is_alive(pa.value()));
    ASTRAL_CHECK(!doc.world().is_alive(ch.value()));
    ASTRAL_CHECK(doc.world().is_slot_reserved(gp.value()));
    ASTRAL_CHECK(doc.world().is_slot_reserved(ch.value()));

    auto decoy1 = doc.spawn_entity("Decoy1");
    auto decoy2 = doc.spawn_entity("Decoy2");
    ASTRAL_REQUIRE(decoy1.ok() && decoy2.ok());
    ASTRAL_CHECK(decoy1.value().index != gp.value().index);
    ASTRAL_CHECK(decoy2.value().index != ch.value().index);

    ASTRAL_REQUIRE(doc.undo().ok());
    ASTRAL_REQUIRE(doc.undo().ok());
    ASTRAL_REQUIRE(doc.undo().ok());

    ASTRAL_CHECK(doc.world().is_alive(gp.value()));
    ASTRAL_CHECK(doc.world().is_alive(pa.value()));
    ASTRAL_CHECK(doc.world().is_alive(ch.value()));
    const auto* ch_parent = doc.world().get<world::ChildOf>(ch.value());
    ASTRAL_REQUIRE(ch_parent != nullptr);
    ASTRAL_CHECK(ch_parent->parent == pa.value());
    const auto* ch_wt = doc.world().get<world::WorldTransform>(ch.value());
    ASTRAL_REQUIRE(ch_wt != nullptr);
    ASTRAL_CHECK_NEAR(ch_wt->matrix.cols[3].x, 12.0f, 1.0e-4f);
    const auto* cfg = doc.world().get<TestBumperConfig>(ch.value());
    ASTRAL_REQUIRE(cfg != nullptr);
    ASTRAL_CHECK(cfg->mode == TestBumperMode::Super);

    ASTRAL_REQUIRE(doc.redo().ok());
    ASTRAL_CHECK(!doc.world().is_alive(gp.value()));
    doc.commands().clear(doc.world());
    ASTRAL_CHECK(!doc.world().is_slot_reserved(gp.value()));
    ASTRAL_CHECK(!doc.world().is_slot_reserved(ch.value()));
}

ASTRAL_TEST(editor_core_transactions_noop_pruning_coalescing_and_dirty) {
    using namespace astral;
    using namespace astral::editor_core;

    core::TypeRegistry reg;
    register_test_types(reg);
    EditorDocument doc(reg, "TxTest");
    ASTRAL_CHECK(!doc.is_dirty());

    auto e = doc.spawn_entity("Hero");
    ASTRAL_REQUIRE(e.ok());
    ASTRAL_REQUIRE(doc.add_component(e.value(), "TestBumperConfig").ok());
    ASTRAL_REQUIRE(doc.mark_saved().ok());
    ASTRAL_CHECK(!doc.is_dirty());

    const size_t undo_before = doc.commands().undo_count();
    const uint64_t rev_before = doc.commands().revision();
    doc.begin_transaction("EmptyTx");
    ASTRAL_REQUIRE(doc.commit_transaction().ok());
    ASTRAL_CHECK(doc.commands().undo_count() == undo_before);
    ASTRAL_CHECK(doc.commands().revision() == rev_before);
    ASTRAL_CHECK(!doc.is_dirty());

    ASTRAL_REQUIRE(
        doc.set_property(e.value(), "TestBumperConfig", "power", core::JsonValue(20.0), 99U).ok());
    ASTRAL_REQUIRE(
        doc.set_property(e.value(), "TestBumperConfig", "power", core::JsonValue(45.0), 99U).ok());
    ASTRAL_REQUIRE(
        doc.set_property(e.value(), "TestBumperConfig", "power", core::JsonValue(80.0), 99U).ok());
    ASTRAL_CHECK(doc.commands().undo_count() == undo_before + 1U);
    ASTRAL_CHECK(doc.is_dirty());
    ASTRAL_CHECK_NEAR(doc.world().get<TestBumperConfig>(e.value())->power, 80.0f, 1.0e-4f);

    ASTRAL_REQUIRE(doc.undo().ok());
    ASTRAL_CHECK_NEAR(doc.world().get<TestBumperConfig>(e.value())->power, 10.0f, 1.0e-4f);
    ASTRAL_CHECK(!doc.is_dirty());

    {
        ScopedTransaction st(doc.commands(), doc.world(), reg, "RollbackScope");
        ASTRAL_REQUIRE(
            doc.set_property(e.value(), "TestBumperConfig", "power", core::JsonValue(66.0)).ok());
        ASTRAL_CHECK_NEAR(doc.world().get<TestBumperConfig>(e.value())->power, 66.0f, 1.0e-4f);
    }
    ASTRAL_CHECK_NEAR(doc.world().get<TestBumperConfig>(e.value())->power, 10.0f, 1.0e-4f);
    ASTRAL_CHECK(!doc.is_dirty());
}

ASTRAL_TEST(editor_core_inspector_dom_multi_edit_validation_and_patches) {
    using namespace astral;
    using namespace astral::editor_core;

    core::TypeRegistry reg;
    register_test_types(reg);
    EditorDocument doc(reg, "InspectorTest");

    auto e1 = doc.spawn_entity("BumperA");
    auto e2 = doc.spawn_entity("BumperB");
    ASTRAL_REQUIRE(e1.ok() && e2.ok());
    ASTRAL_REQUIRE(doc.add_component(e1.value(), "TestBumperConfig").ok());
    ASTRAL_REQUIRE(doc.add_component(e2.value(), "TestBumperConfig").ok());
    ASTRAL_REQUIRE(
        doc.set_property(e2.value(), "TestBumperConfig", "power", core::JsonValue(50.0)).ok());

    const world::Entity sel[2] = {e1.value(), e2.value()};
    doc.select(sel);
    InspectorDom dom1;
    ASTRAL_CHECK(!doc.refresh_inspector(dom1).empty());

    const PropertyNode* power_node = dom1.find_by_path("TestBumperConfig.power");
    const PropertyNode* mode_node = dom1.find_by_path("TestBumperConfig.mode");
    const PropertyNode* ro_node = dom1.find_by_path("TestBumperConfig.read_only_id");
    ASTRAL_REQUIRE(power_node != nullptr && mode_node != nullptr && ro_node != nullptr);
    ASTRAL_CHECK(power_node->mixed);
    ASTRAL_CHECK(core::has_flag(power_node->attr.flags, core::FieldAttrFlags::HasRange));
    ASTRAL_CHECK(!mode_node->mixed);
    ASTRAL_CHECK(mode_node->enum_names.size() == 3U);
    ASTRAL_CHECK(core::has_flag(ro_node->attr.flags, core::FieldAttrFlags::ReadOnly));

    ASTRAL_CHECK(
        !doc.set_property(e1.value(), "TestBumperConfig", "read_only_id", core::JsonValue(99))
             .ok());
    ASTRAL_CHECK(
        !doc.set_property(e1.value(), "TestBumperConfig", "power", core::JsonValue(150.0)).ok());
    ASTRAL_CHECK(!doc.set_property(e1.value(), "TestBumperConfig", "power",
                                   core::JsonValue(std::numeric_limits<double>::quiet_NaN()))
                      .ok());
    ASTRAL_CHECK(
        !doc.set_property(e1.value(), "TestBumperConfig", "power", core::JsonValue(1.0e200)).ok());

    ASTRAL_REQUIRE(
        doc.set_property_on_selection("TestBumperConfig", "power", core::JsonValue(75.0)).ok());
    InspectorDom dom2;
    const auto delta = doc.refresh_inspector(dom2);
    ASTRAL_CHECK(delta.size() == 1U);
    ASTRAL_CHECK(delta[0].kind == PatchKind::Update);
    ASTRAL_CHECK(delta[0].path == "TestBumperConfig.power");
    ASTRAL_CHECK(!delta[0].node.mixed);
    ASTRAL_CHECK_NEAR(delta[0].node.value.as_double(), 75.0, 1.0e-4);
}

ASTRAL_TEST(editor_core_binary_json_rfc6902_and_pie_isolation) {
    using namespace astral;
    using namespace astral::editor_core;

    core::TypeRegistry reg;
    register_test_types(reg);
    EditorDocument doc(reg, "SerializePieTest");

    auto root = doc.spawn_entity("TableRoot");
    auto ball = doc.spawn_entity("SteelBall", root.value());
    ASTRAL_REQUIRE(root.ok() && ball.ok());
    ASTRAL_REQUIRE(doc.add_component(ball.value(), "TestBumperConfig").ok());
    const core::AssetId aid = core::AssetId::from_path("meshes/ball.glb", 2U);
    ASTRAL_REQUIRE(doc.set_property(ball.value(), "TestBumperConfig", "mesh_asset",
                                    core::JsonValue(aid.to_string()))
                       .ok());
    ASTRAL_REQUIRE(doc.mark_saved().ok());

    auto j1 = doc.save_to_json();
    ASTRAL_REQUIRE(j1.ok());
    world::World restored_json_world;
    ASTRAL_REQUIRE(deserialize_world_json(j1.value(), restored_json_world, reg).ok());
    ASTRAL_CHECK(restored_json_world.is_alive(root.value()));
    ASTRAL_CHECK(restored_json_world.is_alive(ball.value()));
    const auto* rcfg = restored_json_world.get<TestBumperConfig>(ball.value());
    ASTRAL_REQUIRE(rcfg != nullptr);
    ASTRAL_CHECK(rcfg->mesh_asset == aid);

    core::JsonValue::Object base_o;
    base_o.emplace("a/b", core::JsonValue(1));
    base_o.emplace("c~d", core::JsonValue("old"));
    core::JsonValue::Object next_o;
    next_o.emplace("a/b", core::JsonValue(2));
    next_o.emplace("new_key", core::JsonValue(true));
    const core::JsonValue patch =
        compute_rfc6902_diff(core::JsonValue(base_o), core::JsonValue(next_o));
    auto patched = apply_rfc6902_diff(core::JsonValue(base_o), patch);
    ASTRAL_REQUIRE(patched.ok());
    ASTRAL_CHECK(patched.value() == core::JsonValue(next_o));

    PieController pie;
    pie.set_step_callback([](world::World& rw, double dt) {
        for (const world::Entity e : rw.all_entities()) {
            if (auto* lt = rw.get_mut<world::LocalTransform>(e)) {
                lt->value.position.x += static_cast<float>(dt * 10.0);
            }
        }
    });
    ASTRAL_CHECK(!pie.step().ok());
    ASTRAL_REQUIRE(pie.start(doc.world(), reg).ok());
    ASTRAL_CHECK(pie.state() == PieState::Playing);
    ASTRAL_CHECK(!pie.start(doc.world(), reg).ok());
    ASTRAL_REQUIRE(pie.step(0.1, 3U).ok());
    ASTRAL_REQUIRE(pie.pause().ok());
    ASTRAL_CHECK(pie.state() == PieState::Paused);
    ASTRAL_REQUIRE(pie.step(0.1, 2U).ok());
    ASTRAL_CHECK(pie.step_count() == 5U);
    ASTRAL_REQUIRE(pie.resume().ok());
    ASTRAL_CHECK(pie.state() == PieState::Playing);

    (void)pie.runtime_world()->spawn();
    ASTRAL_CHECK(pie.runtime_world()->entity_count() == 3U);
    ASTRAL_CHECK_NEAR(
        pie.runtime_world()->get<world::LocalTransform>(ball.value())->value.position.x, 5.0f,
        1.0e-3f);
    pie.stop();
    ASTRAL_CHECK(pie.state() == PieState::Edit);
    ASTRAL_CHECK(pie.runtime_world() == nullptr);
    ASTRAL_CHECK(doc.world().entity_count() == 2U);
    ASTRAL_CHECK_NEAR(doc.world().get<world::LocalTransform>(ball.value())->value.position.x, 0.0f,
                      1.0e-4f);
}

ASTRAL_TEST(editor_core_staging_vector_undo_range_and_delete_guards) {
    using namespace astral;
    using namespace astral::editor_core;

    core::TypeRegistry reg;
    register_test_types(reg);
    EditorDocument doc(reg, "BlockingRegressions");

    // Blocking #1: spawn -> undo -> redo cleanly without touching expired stack out_entity.
    world::Entity spawned{};
    {
        auto s = doc.spawn_entity("Spawned");
        ASTRAL_REQUIRE(s.ok());
        spawned = s.value();
    }
    ASTRAL_REQUIRE(doc.undo().ok());
    ASTRAL_REQUIRE(doc.redo().ok());
    ASTRAL_CHECK(doc.world().is_alive(spawned));

    // Blocking #5 & NOTE #1: sibling order [A, B, C] on delete/reparent undo + no-op reparent.
    auto p = doc.spawn_entity("Parent").value();
    auto a = doc.spawn_entity("A", p).value();
    auto b = doc.spawn_entity("B", p).value();
    auto c = doc.spawn_entity("C", p).value();
    ASTRAL_REQUIRE(doc.delete_entity(b).ok());
    ASTRAL_REQUIRE(doc.undo().ok());
    const auto* ch1 = doc.world().get<world::Children>(p);
    ASTRAL_REQUIRE(ch1 != nullptr && ch1->list.size() == 3U);
    ASTRAL_CHECK(ch1->list[0] == a && ch1->list[1] == b && ch1->list[2] == c);
    ASTRAL_REQUIRE(doc.reparent(b, {}).ok());
    ASTRAL_REQUIRE(doc.undo().ok());
    const auto* ch2 = doc.world().get<world::Children>(p);
    ASTRAL_REQUIRE(ch2 != nullptr && ch2->list.size() == 3U);
    ASTRAL_CHECK(ch2->list[0] == a && ch2->list[1] == b && ch2->list[2] == c);
    const size_t uc = doc.commands().undo_count();
    ASTRAL_REQUIRE(doc.reparent(b, p).ok());
    ASTRAL_CHECK(doc.commands().undo_count() == uc);

    // Blocking #6, #7, #10, NOTE #2: staging, whole-vec/struct/quat.w undo, unwrapped DOM, vec
    // range.
    ASTRAL_REQUIRE(doc.add_component(spawned, "TestBumperConfig").ok());
    ASTRAL_REQUIRE(doc.add_component(spawned, "TestRangeVecConfig").ok());
    ASTRAL_CHECK(!doc.set_property(spawned, "TestBumperConfig", ".",
                                   core::JsonValue(core::JsonValue::Object{
                                       {"power", core::JsonValue(25.0)},
                                       {"read_only_id", core::JsonValue(99)}}))
                      .ok());
    ASTRAL_CHECK_NEAR(doc.world().get<TestBumperConfig>(spawned)->power, 10.0f, 1.0e-4f);
    ASTRAL_REQUIRE(
        doc.set_property(spawned, "TestBumperConfig", ".",
                         core::JsonValue(core::JsonValue::Object{{"power", core::JsonValue(42.0)}}))
            .ok());
    ASTRAL_REQUIRE(doc.undo().ok());
    ASTRAL_CHECK_NEAR(doc.world().get<TestBumperConfig>(spawned)->power, 10.0f, 1.0e-4f);
    ASTRAL_REQUIRE(doc.redo().ok());
    ASTRAL_CHECK_NEAR(doc.world().get<TestBumperConfig>(spawned)->power, 42.0f, 1.0e-4f);

    ASTRAL_REQUIRE(doc.set_property(spawned, "LocalTransform", "value.position",
                                    core::JsonValue(core::JsonValue::Array{1.0, 2.0, 3.0}))
                       .ok());
    ASTRAL_REQUIRE(
        doc.set_property(spawned, "LocalTransform", "value.rotation.w", core::JsonValue(0.5)).ok());
    doc.select(std::span<const world::Entity>(&spawned, 1U));
    InspectorDom dom = doc.build_inspector();
    const PropertyNode* pos_n = dom.find_by_path("LocalTransform.value.position");
    ASTRAL_REQUIRE(pos_n != nullptr);
    ASTRAL_CHECK(pos_n->value.find("") == nullptr && pos_n->value.find("x") != nullptr);
    ASTRAL_REQUIRE(doc.undo().ok());
    ASTRAL_REQUIRE(doc.undo().ok());
    ASTRAL_CHECK_NEAR(doc.world().get<world::LocalTransform>(spawned)->value.position.x, 0.0f,
                      1.0e-4f);
    ASTRAL_REQUIRE(doc.redo().ok());
    ASTRAL_CHECK_NEAR(doc.world().get<world::LocalTransform>(spawned)->value.position.x, 1.0f,
                      1.0e-4f);

    ASTRAL_CHECK(!doc.set_property(spawned, "TestRangeVecConfig", "bounded_offset",
                                   core::JsonValue(core::JsonValue::Array{2.0, 0.0, 0.0}))
                      .ok());
    ASTRAL_REQUIRE(doc.set_property(spawned, "TestRangeVecConfig", "bounded_offset",
                                    core::JsonValue(core::JsonValue::Array{0.25, 0.5, 0.75}))
                       .ok());

    // Blocking #4: incomplete nested capture rejects delete before despawning.
    auto broken = doc.spawn_entity("Broken").value();
    ASTRAL_REQUIRE(doc.add_component(broken, "BrokenOuterConfig").ok());
    ASTRAL_CHECK(!doc.delete_entity(broken).ok());
    ASTRAL_CHECK(doc.world().is_alive(broken));
}

ASTRAL_TEST(editor_core_coalescing_noop_seal_compound_and_dom_patches) {
    using namespace astral;
    using namespace astral::editor_core;

    core::TypeRegistry reg;
    register_test_types(reg);
    EditorDocument doc(reg, "CoalesceDom");
    auto e = doc.spawn_entity("Target").value();
    ASTRAL_REQUIRE(doc.add_component(e, "TestBumperConfig").ok());
    ASTRAL_REQUIRE(doc.mark_saved().ok());

    // Blocking #8: coalescing partial Transform edits + save merge seal.
    ASTRAL_REQUIRE(
        doc.set_property(e, "LocalTransform", "value",
                         core::JsonValue(core::JsonValue::Object{
                             {"position", core::JsonValue(core::JsonValue::Array{1.0, 0.0, 0.0})}}),
                         55U)
            .ok());
    ASTRAL_REQUIRE(
        doc.set_property(e, "LocalTransform", "value",
                         core::JsonValue(core::JsonValue::Object{
                             {"scale", core::JsonValue(core::JsonValue::Array{2.0, 2.0, 2.0})}}),
                         55U)
            .ok());
    ASTRAL_REQUIRE(doc.undo().ok());
    ASTRAL_REQUIRE(doc.redo().ok());
    const auto* lt = doc.world().get<world::LocalTransform>(e);
    ASTRAL_CHECK_NEAR(lt->value.position.x, 1.0f, 1.0e-4f);
    ASTRAL_CHECK_NEAR(lt->value.scale.x, 2.0f, 1.0e-4f);

    ASTRAL_REQUIRE(doc.mark_saved().ok());
    ASTRAL_REQUIRE(
        doc.set_property(e, "LocalTransform", "value",
                         core::JsonValue(core::JsonValue::Object{
                             {"position", core::JsonValue(core::JsonValue::Array{9.0, 0.0, 0.0})}}),
                         55U)
            .ok());
    ASTRAL_REQUIRE(doc.undo().ok());
    ASTRAL_CHECK(!doc.is_dirty());
    ASTRAL_CHECK_NEAR(doc.world().get<world::LocalTransform>(e)->value.position.x, 1.0f, 1.0e-4f);

    // NOTE #1 & NOTE #4: effective no-op tx creates zero dirty/undo; open tx blocks save.
    doc.begin_transaction("NoopTx");
    ASTRAL_CHECK(!doc.save_to_json().ok());
    ASTRAL_REQUIRE(doc.set_property(e, "TestBumperConfig", "power", core::JsonValue(10.0)).ok());
    ASTRAL_REQUIRE(doc.commit_transaction().ok());
    ASTRAL_CHECK(!doc.is_dirty());

    // Blocking #11: clear_selection emits Remove patches; structural ID shift emits Update.
    doc.select(std::span<const world::Entity>(&e, 1U));
    InspectorDom dom1;
    (void)doc.refresh_inspector(dom1);
    ASTRAL_REQUIRE(doc.remove_component(e, "LocalTransform").ok());
    InspectorDom dom_shift;
    const auto shift_patches = doc.refresh_inspector(dom_shift);
    bool saw_remove_lt = false;
    bool saw_update_bumper = false;
    for (const PropertyPatch& p : shift_patches) {
        saw_remove_lt =
            saw_remove_lt || (p.kind == PatchKind::Remove && p.path == "LocalTransform");
        saw_update_bumper =
            saw_update_bumper || (p.kind == PatchKind::Update && p.path == "TestBumperConfig");
    }
    ASTRAL_CHECK(saw_remove_lt && saw_update_bumper);

    doc.clear_selection();
    InspectorDom dom2;
    const auto clear_patches = doc.refresh_inspector(dom2);
    ASTRAL_CHECK(!clear_patches.empty() && clear_patches[0].kind == PatchKind::Remove);

    // Blocking #9: failed compound revert compensates already-reverted children.
    struct FailRevertCmd final : IEditorCommand {
        [[nodiscard]] std::string_view label() const noexcept override { return "FailRevert"; }
        core::Result<void> apply(world::World&, const core::TypeRegistry&) override {
            return core::Result<void>::success();
        }
        core::Result<void> revert(world::World&, const core::TypeRegistry&) override {
            return core::Error::make(core::ErrorCode::InternalError, "Injected revert failure");
        }
    };
    CommandStack stack;
    world::World cw;
    world::Entity spawned{};
    stack.begin_transaction("CompoundComp");
    ASTRAL_REQUIRE(stack.execute(std::make_unique<FailRevertCmd>(), cw, reg).ok());
    ASTRAL_REQUIRE(stack.execute(make_spawn_entity_command("Child", {}, &spawned), cw, reg).ok());
    ASTRAL_REQUIRE(stack.commit_transaction(cw).ok());
    ASTRAL_CHECK(!stack.undo(cw, reg).ok());
    ASTRAL_CHECK(cw.is_alive(spawned));
    stack.clear(cw);
}

ASTRAL_TEST(editor_core_atomic_serializer_patch_and_pie_stop) {
    using namespace astral;
    using namespace astral::editor_core;

    core::TypeRegistry reg;
    register_test_types(reg);

    // Blocking #12: malformed JSON & binary leave out_world untouched and retryable.
    world::World src;
    const world::Entity s0 = src.spawn();
    (void)src.add<world::Name>(s0, {"Valid"});
    auto valid_bin = serialize_world_binary(src, reg);
    ASTRAL_REQUIRE(valid_bin.ok());

    std::vector<uint8_t> with_trailing = valid_bin.value();
    with_trailing.push_back(0xAAU);
    world::World out_w;
    ASTRAL_CHECK(!deserialize_world_binary(with_trailing, out_w, reg).ok());
    ASTRAL_CHECK(out_w.entity_count() == 0U);
    ASTRAL_REQUIRE(deserialize_world_binary(valid_bin.value(), out_w, reg).ok());
    ASTRAL_CHECK(out_w.entity_count() == 1U);

    const auto bad_comps = core::parse_json(
        R"({"format":"astral_scene","version":1,"entities":[{"index":0,"generation":1,"components":[]}]})");
    const auto cycle_json = core::parse_json(
        R"({"format":"astral_scene","version":1,"entities":[
            {"index":0,"generation":1,"parent_index":1,"parent_generation":1,"components":{}},
            {"index":1,"generation":1,"parent_index":0,"parent_generation":1,"components":{}}]})");
    world::World bad_w;
    ASTRAL_CHECK(!deserialize_world_json(bad_comps.value(), bad_w, reg).ok());
    ASTRAL_CHECK(!deserialize_world_json(cycle_json.value(), bad_w, reg).ok());
    ASTRAL_CHECK(bad_w.entity_count() == 0U);

    // NOTE #3: RFC 6901 /01 index rejected, RFC 6902 test supported, root remove rejected.
    const auto base = core::parse_json(R"({"arr":[10,20,30]})").value();
    const auto bad_lead0 = core::parse_json(R"([{"op":"remove","path":"/arr/01"}])").value();
    const auto root_rm = core::parse_json(R"([{"op":"remove","path":""}])").value();
    const auto test_ok = core::parse_json(R"([{"op":"test","path":"/arr/1","value":20}])").value();
    const auto test_fail =
        core::parse_json(R"([{"op":"test","path":"/arr/1","value":99}])").value();
    ASTRAL_CHECK(!apply_rfc6902_diff(base, bad_lead0).ok());
    ASTRAL_CHECK(!apply_rfc6902_diff(base, root_rm).ok());
    ASTRAL_CHECK(apply_rfc6902_diff(base, test_ok).ok());
    ASTRAL_CHECK(!apply_rfc6902_diff(base, test_fail).ok());

    // Blocking #13: PieController::stop() from inside step_callback_ is deferred safely.
    PieController pie;
    pie.set_step_callback([&pie](world::World&, double) { pie.stop(); });
    ASTRAL_REQUIRE(pie.start(src, reg).ok());
    ASTRAL_REQUIRE(pie.step(0.016, 4U).ok());
    ASTRAL_CHECK(pie.state() == PieState::Edit);
    ASTRAL_CHECK(pie.runtime_world() == nullptr);
}

ASTRAL_TEST_MAIN()
