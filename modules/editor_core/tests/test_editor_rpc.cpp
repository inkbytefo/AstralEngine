#include "astral/agent_control/registry.hpp"
#include "astral/editor_core/editor_session.hpp"
#include "astral/world/components.hpp"

#include "astral_test.hpp"

#include <cstdio>
#include <string>
#include <thread>

namespace {

using namespace astral;
using namespace astral::agent_control;

RpcResponse call_rpc(CommandRegistry& reg, world::World& w, const core::TypeRegistry& tr,
                     std::string method, core::JsonValue params = core::JsonValue::Object{}) {
    RpcRequest req{};
    req.id = core::JsonValue(1);
    req.has_id = true;
    req.method = std::move(method);
    req.params = std::move(params);
    RpcContext ctx{&w, &tr, nullptr, nullptr};
    return reg.dispatch(req, ctx);
}

} // namespace

ASTRAL_TEST(editor_core_all_14_agent_rpcs_and_pie_authoring_guard) {
    editor_core::EditorSession session;
    CommandRegistry rpc;
    session.register_rpc_methods(rpc);

    auto& w = session.active_document()->world();
    const auto& tr = session.registry();

    ASTRAL_CHECK(!call_rpc(rpc, w, tr, "editor.begin_tx",
                           core::JsonValue(core::JsonValue::Object{{"label", "CreatePair"}}))
                      .is_error);

    const RpcResponse sp1 = call_rpc(rpc, w, tr, "editor.spawn_entity",
                                     core::JsonValue(core::JsonValue::Object{{"name", "Bumper1"}}));
    ASTRAL_REQUIRE(!sp1.is_error);
    const core::JsonValue ent1 = *sp1.result.find("entity");

    const RpcResponse sp2 = call_rpc(rpc, w, tr, "editor.spawn_entity",
                                     core::JsonValue(core::JsonValue::Object{{"name", "Bumper2"}}));
    ASTRAL_REQUIRE(!sp2.is_error);
    const core::JsonValue ent2 = *sp2.result.find("entity");

    ASTRAL_CHECK(!call_rpc(rpc, w, tr, "editor.commit_tx").is_error);
    ASTRAL_CHECK(session.active_document()->world().entity_count() == 2U);

    core::JsonValue::Array sel_arr;
    sel_arr.push_back(ent1);
    ASTRAL_CHECK(!call_rpc(rpc, w, tr, "editor.select",
                           core::JsonValue(core::JsonValue::Object{{"entities", sel_arr}}))
                      .is_error);
    const RpcResponse dom_resp = call_rpc(rpc, w, tr, "editor.get_inspector_dom");
    ASTRAL_REQUIRE(!dom_resp.is_error);
    ASTRAL_CHECK(dom_resp.result.find("nodes") != nullptr);

    ASTRAL_CHECK(!call_rpc(rpc, w, tr, "editor.set_property",
                           core::JsonValue(core::JsonValue::Object{
                               {"component", "LocalTransform"},
                               {"field_path", "value.position.x"},
                               {"value", core::JsonValue(4.5)},
                           }))
                      .is_error);
    ASTRAL_CHECK(call_rpc(rpc, w, tr, "editor.set_property",
                          core::JsonValue(core::JsonValue::Object{
                              {"component", "LocalTransform"},
                              {"field_path", "value.position.x"},
                              {"value", core::JsonValue(1.0e200)},
                          }))
                     .is_error);

    ASTRAL_CHECK(!call_rpc(rpc, w, tr, "editor.undo").is_error);
    ASTRAL_CHECK(!call_rpc(rpc, w, tr, "editor.redo").is_error);

    ASTRAL_CHECK(!call_rpc(rpc, w, tr, "editor.delete_entity",
                           core::JsonValue(core::JsonValue::Object{{"entity", ent2}}))
                      .is_error);
    ASTRAL_CHECK(session.active_document()->world().entity_count() == 1U);
    ASTRAL_CHECK(!call_rpc(rpc, w, tr, "editor.undo").is_error);
    ASTRAL_CHECK(session.active_document()->world().entity_count() == 2U);

    const std::string tmp_scene = "test_editor_rpc_scene.json";
    ASTRAL_CHECK(!call_rpc(rpc, w, tr, "editor.save",
                           core::JsonValue(core::JsonValue::Object{{"path", tmp_scene}}))
                      .is_error);
    const RpcResponse open_r = call_rpc(
        rpc, w, tr, "editor.open", core::JsonValue(core::JsonValue::Object{{"path", tmp_scene}}));
    std::remove(tmp_scene.c_str());
    ASTRAL_REQUIRE(!open_r.is_error);
    ASTRAL_CHECK(open_r.result.find("entity_count")->as_int() == 2);

    ASTRAL_CHECK(!call_rpc(rpc, w, tr, "editor.pie_start").is_error);
    ASTRAL_CHECK(session.pie().state() == editor_core::PieState::Playing);
    ASTRAL_CHECK(call_rpc(rpc, w, tr, "editor.spawn_entity",
                          core::JsonValue(core::JsonValue::Object{{"name", "Blocked"}}))
                     .is_error);
    ASTRAL_CHECK(
        !call_rpc(rpc, w, tr, "editor.pie_step",
                  core::JsonValue(core::JsonValue::Object{{"frames", 3}, {"fixed_dt", 0.016}}))
             .is_error);
    ASTRAL_CHECK(session.pie().step_count() == 3U);
    ASTRAL_CHECK(!call_rpc(rpc, w, tr, "editor.pie_stop").is_error);
    ASTRAL_CHECK(session.pie().state() == editor_core::PieState::Edit);

    session.unregister_rpc_methods(rpc);
    ASTRAL_CHECK(!rpc.has_method("editor.spawn_entity"));
}

ASTRAL_TEST(editor_core_rpc_session_lifetime_and_policy_guards) {
    CommandRegistry rpc;
    {
        editor_core::EditorSession session;
        session.register_rpc_methods(rpc);
        auto& w = session.active_document()->world();
        const auto& tr = session.registry();

        ASTRAL_CHECK(!call_rpc(rpc, w, tr, "editor.begin_tx").is_error);
        ASTRAL_CHECK(!call_rpc(rpc, w, tr, "editor.spawn_entity",
                               core::JsonValue(core::JsonValue::Object{{"name", "InTx"}}))
                          .is_error);
        // NOTE #4: save and PiE start must reject while a transaction is open.
        ASTRAL_CHECK(call_rpc(rpc, w, tr, "editor.save").is_error);
        ASTRAL_CHECK(call_rpc(rpc, w, tr, "editor.pie_start").is_error);
        ASTRAL_CHECK(!call_rpc(rpc, w, tr, "editor.commit_tx").is_error);

        ASTRAL_CHECK(!call_rpc(rpc, w, tr, "editor.pie_start").is_error);
        ASTRAL_CHECK(call_rpc(rpc, w, tr, "editor.save").is_error);
        ASTRAL_CHECK(!call_rpc(rpc, w, tr, "editor.pie_stop").is_error);
    }

    // Blocking #2: RPC handlers must safely reject after EditorSession destruction.
    world::World dummy_w;
    core::TypeRegistry dummy_tr;
    const RpcResponse dead = call_rpc(rpc, dummy_w, dummy_tr, "editor.spawn_entity",
                                      core::JsonValue(core::JsonValue::Object{{"name", "Late"}}));
    ASTRAL_CHECK(dead.is_error);
}

ASTRAL_TEST(editor_core_rpc_v2_open_types_and_unregister) {
    CommandRegistry rpc;
    editor_core::EditorSession sess_a;
    editor_core::EditorSession sess_b;
    sess_a.register_rpc_methods(rpc);
    sess_b.register_rpc_methods(rpc);

    // NOTE #3: Unregistering Session A after Session B overwrote methods preserves Session B.
    sess_a.unregister_rpc_methods(rpc);
    ASTRAL_CHECK(rpc.has_method("editor.spawn_entity"));

    auto& w = sess_b.active_document()->world();
    const auto& tr = sess_b.registry();
    const size_t doc_b1 = sess_b.create_document("SecondDoc");
    ASTRAL_CHECK(sess_b.set_active_document(0U));
    ASTRAL_REQUIRE(!call_rpc(rpc, w, tr, "editor.spawn_entity",
                             core::JsonValue(core::JsonValue::Object{{"name", "DocZeroEnt"}}))
                        .is_error);

    // Blocking #14: Failed inline editor.open preserves active_document_index (0, not doc_b1).
    const RpcResponse bad_open = call_rpc(
        rpc, w, tr, "editor.open",
        core::JsonValue(core::JsonValue::Object{
            {"json", core::JsonValue(core::JsonValue::Object{{"bad", core::JsonValue(1)}})}}));
    ASTRAL_CHECK(bad_open.is_error);
    ASTRAL_CHECK(sess_b.active_document_index() == 0U);
    ASTRAL_CHECK(sess_b.active_document_index() != doc_b1);

    // NOTE #2: Non-string field_path is rejected instead of performing whole-component write.
    const auto ents = sess_b.active_document()->world().all_entities();
    ASTRAL_REQUIRE(ents.size() == 1U);
    core::JsonValue::Array sel_arr;
    sel_arr.emplace_back(core::JsonValue::Object{
        {"world_id", static_cast<int64_t>(sess_b.active_document()->world().id())},
        {"index", ents[0].index},
        {"generation", ents[0].generation},
    });
    ASTRAL_REQUIRE(!call_rpc(rpc, w, tr, "editor.select",
                             core::JsonValue(core::JsonValue::Object{{"entities", sel_arr}}))
                        .is_error);
    const RpcResponse bad_fp =
        call_rpc(rpc, w, tr, "editor.set_property",
                 core::JsonValue(core::JsonValue::Object{
                     {"component", "Name"},
                     {"field_path", 7},
                     {"value", core::JsonValue::Object{{"value", "Renamed"}}},
                 }));
    ASTRAL_CHECK(bad_fp.is_error);
    ASTRAL_CHECK(sess_b.active_document()->world().get<world::Name>(ents[0])->value ==
                 "DocZeroEnt");
}

ASTRAL_TEST(editor_core_rpc_v3_world_scoping_and_owner_thread) {
    CommandRegistry rpc;
    editor_core::EditorSession session;
    session.register_rpc_methods(rpc);

    const size_t doc1 = session.create_document("Second");
    ASTRAL_REQUIRE(session.set_active_document(0U));
    auto& w0 = session.active_document()->world();
    const auto& tr = session.registry();
    const RpcResponse sp0 = call_rpc(rpc, w0, tr, "editor.spawn_entity",
                                     core::JsonValue(core::JsonValue::Object{{"name", "Doc0Ent"}}));
    ASTRAL_REQUIRE(!sp0.is_error);
    const core::JsonValue* ent0_ptr = sp0.result.find("entity");
    ASTRAL_REQUIRE(ent0_ptr != nullptr);
    const core::JsonValue* wid0 = ent0_ptr->find("world_id");
    ASTRAL_REQUIRE(wid0 != nullptr);
    ASTRAL_CHECK(wid0->as_int() == static_cast<int64_t>(w0.id()));

    // Blocking #8: Switch to document 1 and verify doc 0's entity descriptor is rejected.
    ASTRAL_REQUIRE(session.set_active_document(doc1));
    auto& w1 = session.active_document()->world();
    core::JsonValue::Array foreign_sel;
    foreign_sel.push_back(*ent0_ptr);
    ASTRAL_CHECK(call_rpc(rpc, w1, tr, "editor.select",
                          core::JsonValue(core::JsonValue::Object{{"entities", foreign_sel}}))
                     .is_error);
    ASTRAL_CHECK(call_rpc(rpc, w1, tr, "editor.delete_entity",
                          core::JsonValue(core::JsonValue::Object{{"entity", *ent0_ptr}}))
                     .is_error);

    // Blocking #9: Dispatching registered editor RPC from a background thread is rejected.
    RpcResponse bg_resp;
    std::thread bg([&] {
        bg_resp = call_rpc(rpc, w1, tr, "editor.spawn_entity",
                           core::JsonValue(core::JsonValue::Object{{"name", "CrossThread"}}));
    });
    bg.join();
    ASTRAL_CHECK(bg_resp.is_error);
    ASTRAL_CHECK(w1.entity_count() == 0U);
}
