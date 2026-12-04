#include "astral/agent_control/registry.hpp"
#include "astral/core/reflect.hpp"
#include "astral/editor_core/editor_document.hpp"
#include "astral/editor_core/editor_session.hpp"
#include "astral/editor_core/pie_controller.hpp"
#include "astral/editor_core/scene_serializer.hpp"
#include "astral/world/components.hpp"

#include "astral_test.hpp"

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace {

enum class V5Flags : uint8_t {
    A = 1,
    B = 2,
};

struct V5FlagsComp {
    V5Flags bits = V5Flags::A;
};

void register_v5_types(astral::core::TypeRegistry& reg) {
    astral::world::register_core_components(reg);
    reg.register_reflected<V5Flags>();
    reg.register_reflected<V5FlagsComp>();
}

[[nodiscard]] astral::agent_control::RpcResponse
call_v5_rpc(astral::agent_control::CommandRegistry& rpc, astral::world::World& w,
            const astral::core::TypeRegistry& tr, std::string method,
            astral::core::JsonValue params = astral::core::JsonValue::Object{}) {
    astral::agent_control::RpcRequest req{};
    req.id = astral::core::JsonValue(1);
    req.has_id = true;
    req.method = std::move(method);
    req.params = std::move(params);
    return rpc.dispatch(req, astral::agent_control::RpcContext{&w, &tr, nullptr, nullptr});
}

void append_u32_le(std::vector<uint8_t>& out, uint32_t v) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(&v);
    out.insert(out.end(), p, p + sizeof(uint32_t));
}

[[nodiscard]] std::vector<uint8_t>
build_duplicate_name_binary(const astral::core::TypeRegistry& reg) {
    astral::core::BinaryWriteVisitor bw;
    astral::world::Name n{"Dup"};
    const auto* td = reg.find_by_name("Name");
    (void)bw.visit_reflected(*td, &n, &reg);
    const std::vector<uint8_t> payload = bw.take_bytes();

    std::vector<uint8_t> out;
    append_u32_le(out, 0x534C5441U);
    append_u32_le(out, 1U);
    append_u32_le(out, 1U);
    append_u32_le(out, 0U);
    append_u32_le(out, 1U);
    append_u32_le(out, astral::world::Entity::kInvalidIndex);
    append_u32_le(out, astral::world::Entity::kInvalidGeneration);
    append_u32_le(out, 2U);
    for (int i = 0; i < 2; ++i) {
        append_u32_le(out, 4U);
        const char cname[] = "Name";
        out.insert(out.end(), cname, cname + 4U);
        append_u32_le(out, static_cast<uint32_t>(payload.size()));
        out.insert(out.end(), payload.begin(), payload.end());
    }
    return out;
}

} // namespace

ASTRAL_REFLECT_ENUM(V5Flags, "V5Flags", astral::core::EnumEntry{"A", 1},
                    astral::core::EnumEntry{"B", 2});

ASTRAL_REFLECT_STRUCT(V5FlagsComp, "V5FlagsComp", ASTRAL_FIELD(V5FlagsComp, bits));

ASTRAL_TEST(editor_core_v5_set_property_binary_undo_tx_prune_and_atomic_tmp) {
    using namespace astral;
    using namespace astral::editor_core;

    core::TypeRegistry reg;
    register_v5_types(reg);
    EditorDocument doc(reg, "V5PropDoc");

    // Blocking #2: Editing field on combined bitflag enum preserves pre-edit bit pattern on Undo.
    const auto fe = doc.spawn_entity("Alpha").value();
    ASTRAL_REQUIRE(doc.world().add<V5FlagsComp>(fe, {static_cast<V5Flags>(3)}) != nullptr);
    ASTRAL_REQUIRE(doc.set_property(fe, "V5FlagsComp", "bits", core::JsonValue("A")).ok());
    ASTRAL_CHECK(static_cast<uint8_t>(doc.world().get<V5FlagsComp>(fe)->bits) == 1U);
    ASTRAL_REQUIRE(doc.undo().ok());
    ASTRAL_CHECK(static_cast<uint8_t>(doc.world().get<V5FlagsComp>(fe)->bits) == 3U);

    core::JsonValue::Object whole_obj;
    whole_obj.emplace("bits", core::JsonValue("B"));
    ASTRAL_REQUIRE(
        doc.set_property(fe, "V5FlagsComp", "", core::JsonValue(std::move(whole_obj))).ok());
    ASTRAL_CHECK(static_cast<uint8_t>(doc.world().get<V5FlagsComp>(fe)->bits) == 2U);
    ASTRAL_REQUIRE(doc.undo().ok());
    ASTRAL_CHECK(static_cast<uint8_t>(doc.world().get<V5FlagsComp>(fe)->bits) == 3U);

    // NOTE #1: Net-zero rename transaction (including nested) leaves zero undo entry and clean doc.
    (void)doc.remove_component(fe, "V5FlagsComp");
    ASTRAL_REQUIRE(doc.mark_saved().ok());
    const size_t base_undo = doc.commands().undo_count();
    doc.begin_transaction("OuterZero");
    doc.begin_transaction("Inner1");
    ASTRAL_REQUIRE(doc.set_property(fe, "Name", "value", core::JsonValue("Beta")).ok());
    ASTRAL_REQUIRE(doc.commit_transaction().ok());
    doc.begin_transaction("Inner2");
    ASTRAL_REQUIRE(doc.set_property(fe, "Name", "value", core::JsonValue("Alpha")).ok());
    ASTRAL_REQUIRE(doc.commit_transaction().ok());
    ASTRAL_REQUIRE(doc.commit_transaction().ok());
    ASTRAL_CHECK(!doc.is_dirty());
    ASTRAL_CHECK(doc.commands().undo_count() == base_undo);

    // Blocking #5: save_to_file does not clobber pre-existing <path>.astral_tmp sentinel.
    const std::string save_path = "test_v5_save.json";
    const std::string keep_path = save_path + ".astral_tmp";
    {
        std::ofstream ofs{keep_path, std::ios::binary | std::ios::trunc};
        ofs << "KEEP_ME";
    }
    ASTRAL_REQUIRE(doc.save_to_file(save_path).ok());
    ASTRAL_CHECK(std::filesystem::exists(keep_path));
    {
        std::ifstream ifs{keep_path, std::ios::binary};
        std::string text((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        ASTRAL_CHECK(text == "KEEP_ME");
    }
    std::filesystem::remove(keep_path);
    std::filesystem::remove(save_path);
}

ASTRAL_TEST(editor_core_v5_serializer_nonfinite_rpc_open_and_pie) {
    using namespace astral;
    using namespace astral::editor_core;

    core::TypeRegistry reg;
    register_v5_types(reg);

    // Blocking #4: Hook spawning helper entity on first entity rolls back when second fails.
    world::World two_src;
    const auto e0 = two_src.spawn();
    const auto e1 = two_src.spawn();
    ASTRAL_REQUIRE(two_src.add<world::Name>(e0, {"First"}) != nullptr);
    ASTRAL_REQUIRE(two_src.add<world::Name>(e1, {"Second"}) != nullptr);
    const auto two_bin = serialize_world_binary(two_src, reg);
    ASTRAL_REQUIRE(two_bin.ok());

    struct SpawnHelperCtx {
        int count = 0;
    } hctx;
    world::World dst;
    dst.set_hooks<world::Name>(world::ComponentHooks{
        .on_add =
            [](world::World& w, world::Entity e, void*, void* user) {
                auto* ctx = static_cast<SpawnHelperCtx*>(user);
                if (++ctx->count == 1) {
                    (void)w.spawn();
                } else {
                    (void)w.remove<world::Name>(e);
                }
            },
        .user_data = &hctx,
    });
    ASTRAL_CHECK(!deserialize_world_binary(two_bin.value(), dst, reg).ok());
    ASTRAL_CHECK(dst.entity_count() == 0U);

    // NOTE #2: Reject root parent_index=-1 with nonzero parent_generation, and duplicate binary
    // comp.
    const auto bad_root_json =
        core::parse_json(R"({"format":"astral_scene","version":1,"entities":[)"
                         R"({"index":0,"generation":1,"parent_index":-1,)"
                         R"("parent_generation":2,"components":{}}]})")
            .value();
    ASTRAL_CHECK(!deserialize_world_json(bad_root_json, dst, reg).ok());
    ASTRAL_CHECK(!deserialize_world_binary(build_duplicate_name_binary(reg), dst, reg).ok());

    // Blocking #6 & NOTE #3: Nonfinite float rejects save/mark_saved, PiE rejects reused WorldId.
    core::JsonValue ovf_json(core::JsonValue::Object{
        {"f", core::JsonValue(1.0e200)}, {"i", core::JsonValue(int64_t{2147483648LL})}});
    core::JsonReadVisitor ovf_reader(ovf_json);
    float ovf_out = 0.0f;
    int32_t ovf_i32 = 0;
    ASTRAL_CHECK(!ovf_reader.visit_f32("f", ovf_out));
    ASTRAL_CHECK(!ovf_reader.visit_i32("i", ovf_i32));
    {
        core::BinaryWriteVisitor raw_bw(core::BinaryWriteVisitor::kFormatVersion, false);
        float inf_f = std::numeric_limits<float>::infinity();
        ASTRAL_REQUIRE(raw_bw.visit_f32("f", inf_f));
        auto b_bytes = raw_bw.take_bytes();
        core::BinaryReadVisitor strict_br(b_bytes);
        float out_f = 0.0f;
        ASTRAL_CHECK(!strict_br.visit_f32("f", out_f));
        std::vector<uint8_t> bad_bool(b_bytes.begin(), b_bytes.begin() + 8);
        bad_bool.push_back(2U);
        core::BinaryReadVisitor bool_br(bad_bool);
        bool out_b = false;
        ASTRAL_CHECK(!bool_br.visit_bool("b", out_b));
    }
    EditorDocument inf_doc(reg, "InfDoc");
    const auto ie = inf_doc.spawn_entity("InfEnt").value();
    ASTRAL_REQUIRE(inf_doc.mark_saved().ok());
    inf_doc.world().get_mut<world::LocalTransform>(ie)->value.position.x =
        std::numeric_limits<float>::infinity();
    ASTRAL_CHECK(!inf_doc.save_to_json().ok());
    ASTRAL_CHECK(!inf_doc.save_to_file("test_v5_inf_blocked.json").ok());
    ASTRAL_CHECK(!inf_doc.mark_saved().ok());
    PieController pie;
    ASTRAL_CHECK(!pie.start(inf_doc.world(), reg, inf_doc.world().id()).ok());

    // Blocking #7: editor.open returns world_id & entity descriptors usable directly in select/dom.
    EditorSession sess;
    agent_control::CommandRegistry rpc;
    sess.register_rpc_methods(rpc);
    const auto scene_json = serialize_world_json(two_src, reg).value();
    auto& dummy_w = sess.active_document()->world();
    const auto open_r = call_v5_rpc(
        rpc, dummy_w, sess.registry(), "editor.open",
        core::JsonValue(core::JsonValue::Object{{"json", scene_json}, {"name", "Opened"}}));
    ASTRAL_REQUIRE(!open_r.is_error);
    const auto* ents =
        open_r.result.find("entities") ? open_r.result.find("entities")->as_array() : nullptr;
    ASTRAL_REQUIRE(open_r.result.find("world_id") != nullptr && ents && ents->size() == 2U);
    core::JsonValue::Array sel_arr;
    sel_arr.push_back((*ents)[0]);
    auto& live_w = sess.active_document()->world();
    ASTRAL_CHECK(!call_v5_rpc(rpc, live_w, sess.registry(), "editor.select",
                              core::JsonValue(core::JsonValue::Object{{"entities", sel_arr}}))
                      .is_error);
    const auto dom_r = call_v5_rpc(rpc, live_w, sess.registry(), "editor.get_inspector_dom");
    ASTRAL_REQUIRE(!dom_r.is_error && dom_r.result.find("world_id") != nullptr);
    ASTRAL_CHECK(dom_r.result.find("world_id")->as_int() ==
                 open_r.result.find("world_id")->as_int());

    // Wave 5.1 v8: SpawnEntityCommand fails atomically if a Name hook despawns/rejects the entity.
    EditorDocument spawn_hook_doc(reg, "SpawnHookDoc");
    spawn_hook_doc.world().set_hooks<world::Name>(world::ComponentHooks{
        .on_add = [](world::World& w, world::Entity e, void*, void*) { (void)w.despawn(e, false); },
    });
    ASTRAL_CHECK(!spawn_hook_doc.spawn_entity("Doomed").ok());
    ASTRAL_CHECK(spawn_hook_doc.world().entity_count() == 0U);
    ASTRAL_CHECK(spawn_hook_doc.commands().undo_count() == 0U);
}
