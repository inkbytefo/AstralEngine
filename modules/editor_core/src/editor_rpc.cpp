#include "editor_rpc.hpp"

#include "astral/core/visitor.hpp"

#include <charconv>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace astral::editor_core::detail {

namespace {

[[nodiscard]] core::JsonValue
make_schema(std::initializer_list<std::pair<const char*, const char*>> props,
            std::initializer_list<const char*> req = {}) {
    core::JsonValue::Object po;
    for (const auto& [k, t] : props) {
        core::JsonValue::Object f;
        f.emplace("type", core::JsonValue(t));
        po.emplace(k, core::JsonValue(std::move(f)));
    }
    core::JsonValue::Object s;
    s.emplace("type", core::JsonValue("object"));
    s.emplace("properties", core::JsonValue(std::move(po)));
    if (req.size() > 0U) {
        core::JsonValue::Array rarr;
        for (const char* r : req) {
            rarr.emplace_back(r);
        }
        s.emplace("required", core::JsonValue(std::move(rarr)));
    }
    return core::JsonValue(std::move(s));
}

[[nodiscard]] agent_control::RpcError map_core_error(const core::Error& err) {
    using namespace agent_control;
    switch (err.code) {
    case core::ErrorCode::NotFound:
        return RpcError::make(RpcErrorCode::kNotFound, err.message);
    case core::ErrorCode::InvalidArgument:
    case core::ErrorCode::OutOfRange:
    case core::ErrorCode::ParseError:
    case core::ErrorCode::Unsupported:
        return RpcError::make(RpcErrorCode::kInvalidParams, err.message);
    default:
        return RpcError::make(RpcErrorCode::kInternalError, err.message);
    }
}

[[nodiscard]] core::Result<EditorDocument*, agent_control::RpcError>
require_edit_doc(EditorSession& session, bool require_edit_mode) {
    using namespace agent_control;
    if (require_edit_mode && session.pie().state() != PieState::Edit) {
        return RpcError::make(RpcErrorCode::kNotReady,
                              "Authoring mutations are blocked while Play-in-Editor is active");
    }
    EditorDocument* doc = session.active_document();
    if (!doc) {
        return RpcError::make(RpcErrorCode::kNotReady, "No active EditorDocument");
    }
    return doc;
}

[[nodiscard]] core::Result<world::Entity, agent_control::RpcError>
parse_entity_val(const core::JsonValue& val, world::WorldId expected_world_id) {
    using namespace agent_control;
    if (!val.is_object()) {
        return RpcError::make(
            RpcErrorCode::kInvalidParams,
            "Entity descriptor must be an object with index, generation, and world_id");
    }
    const auto* iv = val.find("index");
    const auto* gv = val.find("generation");
    const auto* wv = val.find("world_id");
    constexpr int64_t kMaxU32 = static_cast<int64_t>(std::numeric_limits<uint32_t>::max());
    if (!iv || !gv || !iv->is_int() || !gv->is_int() || iv->as_int() < 0 ||
        iv->as_int() > kMaxU32 || gv->as_int() <= 0 || gv->as_int() > kMaxU32) {
        return RpcError::make(RpcErrorCode::kInvalidParams,
                              "Entity object requires uint32 index and positive generation");
    }
    if (!wv || !wv->is_int() || wv->as_int() < 0 ||
        static_cast<uint64_t>(wv->as_int()) != expected_world_id) {
        return RpcError::make(RpcErrorCode::kInvalidParams,
                              "Entity descriptor world_id does not match target document");
    }
    return world::Entity{static_cast<uint32_t>(iv->as_int()), static_cast<uint32_t>(gv->as_int())};
}

[[nodiscard]] core::JsonValue entity_to_json(world::Entity e, world::WorldId wid) {
    core::JsonValue::Object eo;
    eo.emplace("index", core::JsonValue(e.index));
    eo.emplace("generation", core::JsonValue(e.generation));
    eo.emplace("world_id", core::JsonValue(static_cast<int64_t>(wid)));
    return core::JsonValue(std::move(eo));
}

[[nodiscard]] core::JsonValue make_open_response(const EditorSession& session, size_t idx) {
    const EditorDocument* doc = session.active_document();
    const world::WorldId wid = doc->world().id();
    core::JsonValue::Array entities;
    for (const world::Entity e : doc->world().all_entities()) {
        entities.emplace_back(entity_to_json(e, wid));
    }
    core::JsonValue::Object out;
    out.emplace("doc_index", core::JsonValue(static_cast<int64_t>(idx)));
    out.emplace("name", core::JsonValue(doc->name()));
    out.emplace("world_id", core::JsonValue(static_cast<int64_t>(wid)));
    out.emplace("entity_count", core::JsonValue(doc->world().entity_count()));
    out.emplace("entities", core::JsonValue(std::move(entities)));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_open(EditorSession& session, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be object");
    }
    if (session.pie().state() != PieState::Edit) {
        return RpcError::make(RpcErrorCode::kNotReady, "Cannot open document while PiE is active");
    }
    if (const auto* path_v = params.find("path"); path_v && path_v->is_string()) {
        auto idx = session.open_document(path_v->as_string());
        if (!idx) {
            return map_core_error(idx.error());
        }
        return make_open_response(session, idx.value());
    }
    if (const auto* json_v = params.find("json"); json_v && json_v->is_object()) {
        std::string nm = "Opened";
        if (const auto* nv = params.find("name");
            nv && nv->is_string() && !nv->as_string().empty()) {
            nm = std::string(nv->as_string());
        }
        auto idx = session.open_document_from_json(*json_v, std::move(nm));
        if (!idx) {
            return map_core_error(idx.error());
        }
        return make_open_response(session, idx.value());
    }
    return RpcError::make(RpcErrorCode::kInvalidParams, "Requires 'path' string or 'json' object");
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_save(EditorSession& session, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be object");
    }
    auto doc_res = require_edit_doc(session, true);
    if (!doc_res) {
        return doc_res.error();
    }
    EditorDocument* doc = doc_res.value();
    if (doc->commands().in_transaction()) {
        return RpcError::make(RpcErrorCode::kNotReady, "Cannot save while a transaction is open");
    }
    std::string target_path(doc->file_path());
    if (const auto* pv = params.find("path")) {
        if (!pv->is_string()) {
            return RpcError::make(RpcErrorCode::kInvalidParams, "'path' must be string");
        }
        target_path = std::string(pv->as_string());
    }
    if (!target_path.empty()) {
        if (auto r = doc->save_to_file(target_path); !r) {
            return map_core_error(r.error());
        }
        core::JsonValue::Object out;
        out.emplace("saved", core::JsonValue(true));
        out.emplace("path", core::JsonValue(target_path));
        out.emplace("revision", core::JsonValue(static_cast<int64_t>(doc->commands().revision())));
        return core::JsonValue(std::move(out));
    }
    auto json_res = doc->save_to_json();
    if (!json_res) {
        return map_core_error(json_res.error());
    }
    core::JsonValue::Object out;
    out.emplace("saved", core::JsonValue(true));
    out.emplace("revision", core::JsonValue(static_cast<int64_t>(doc->commands().revision())));
    out.emplace("scene", std::move(json_res.value()));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_spawn(EditorSession& session, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be object");
    }
    auto doc_res = require_edit_doc(session, true);
    if (!doc_res) {
        return doc_res.error();
    }
    std::string name = "Entity";
    if (const auto* nv = params.find("name")) {
        if (!nv->is_string()) {
            return RpcError::make(RpcErrorCode::kInvalidParams, "'name' must be string");
        }
        name = std::string(nv->as_string());
    }
    world::Entity parent{};
    if (const auto* pv = params.find("parent")) {
        auto pe = parse_entity_val(*pv, doc_res.value()->world().id());
        if (!pe) {
            return pe.error();
        }
        if (!doc_res.value()->world().is_alive(pe.value())) {
            return RpcError::make(RpcErrorCode::kNotFound, "Parent entity is not alive");
        }
        parent = pe.value();
    }
    auto sp = doc_res.value()->spawn_entity(std::move(name), parent);
    if (!sp) {
        return map_core_error(sp.error());
    }
    core::JsonValue::Object out;
    out.emplace("entity", entity_to_json(sp.value(), doc_res.value()->world().id()));
    out.emplace("revision",
                core::JsonValue(static_cast<int64_t>(doc_res.value()->commands().revision())));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_delete(EditorSession& session, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be object");
    }
    auto doc_res = require_edit_doc(session, true);
    if (!doc_res) {
        return doc_res.error();
    }
    const auto* ev = params.find("entity");
    if (!ev) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "Missing 'entity'");
    }
    auto e = parse_entity_val(*ev, doc_res.value()->world().id());
    if (!e) {
        return e.error();
    }
    if (auto dr = doc_res.value()->delete_entity(e.value()); !dr) {
        return map_core_error(dr.error());
    }
    core::JsonValue::Object out;
    out.emplace("deleted", core::JsonValue(true));
    out.emplace("revision",
                core::JsonValue(static_cast<int64_t>(doc_res.value()->commands().revision())));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_select(EditorSession& session, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be object");
    }
    auto doc_res = require_edit_doc(session, false);
    if (!doc_res) {
        return doc_res.error();
    }
    EditorDocument* doc = doc_res.value();
    std::vector<world::Entity> next_sel;
    if (const auto* arr_v = params.find("entities")) {
        if (!arr_v->is_array()) {
            return RpcError::make(RpcErrorCode::kInvalidParams, "'entities' must be array");
        }
        for (const core::JsonValue& item : *arr_v->as_array()) {
            auto e = parse_entity_val(item, doc->world().id());
            if (!e) {
                return e.error();
            }
            if (!doc->world().is_alive(e.value())) {
                return RpcError::make(RpcErrorCode::kNotFound, "Selected entity is not alive");
            }
            next_sel.push_back(e.value());
        }
    } else if (const auto* ev = params.find("entity")) {
        auto e = parse_entity_val(*ev, doc->world().id());
        if (!e) {
            return e.error();
        }
        if (!doc->world().is_alive(e.value())) {
            return RpcError::make(RpcErrorCode::kNotFound, "Selected entity is not alive");
        }
        next_sel.push_back(e.value());
    }
    doc->select(next_sel);
    core::JsonValue::Array sel_out;
    for (const world::Entity e : doc->selection()) {
        sel_out.emplace_back(entity_to_json(e, doc->world().id()));
    }
    core::JsonValue::Object out;
    out.emplace("selection", core::JsonValue(std::move(sel_out)));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_get_inspector(EditorSession& session, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be object");
    }
    auto doc_res = require_edit_doc(session, false);
    if (!doc_res) {
        return doc_res.error();
    }
    if (session.pie().is_active() && session.pie().runtime_world()) {
        return build_inspector_dom(*session.pie().runtime_world(), session.registry(),
                                   doc_res.value()->selection(), session.pie().step_count())
            .to_json();
    }
    return doc_res.value()->build_inspector().to_json();
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_set_property(EditorSession& session, const core::JsonValue& params) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be object");
    }
    auto doc_res = require_edit_doc(session, true);
    if (!doc_res) {
        return doc_res.error();
    }
    const auto* val_v = params.find("value");
    if (!val_v) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "Missing 'value'");
    }
    std::string comp_name;
    std::string field_path;
    if (const auto* cv = params.find("component")) {
        if (!cv->is_string() || cv->as_string().empty()) {
            return RpcError::make(RpcErrorCode::kInvalidParams,
                                  "'component' must be a non-empty string");
        }
        comp_name = std::string(cv->as_string());
        if (const auto* fpv = params.find("field_path")) {
            if (!fpv->is_string()) {
                return RpcError::make(RpcErrorCode::kInvalidParams,
                                      "'field_path' must be a string");
            }
            field_path = std::string(fpv->as_string());
        }
    } else if (const auto* pv = params.find("path")) {
        if (!pv->is_string() || pv->as_string().empty()) {
            return RpcError::make(RpcErrorCode::kInvalidParams,
                                  "'path' must be a non-empty string");
        }
        const std::string_view p = pv->as_string();
        const size_t dot = p.find('.');
        comp_name = dot == std::string_view::npos ? std::string(p) : std::string(p.substr(0, dot));
        if (dot != std::string_view::npos) {
            field_path = std::string(p.substr(dot + 1U));
        }
    } else {
        return RpcError::make(RpcErrorCode::kInvalidParams, "Missing 'component' or 'path'");
    }
    uint64_t merge_key = 0U;
    if (const auto* mv = params.find("merge_key")) {
        if (!mv->is_int() || mv->as_int() < 0) {
            return RpcError::make(RpcErrorCode::kInvalidParams, "'merge_key' must be >= 0");
        }
        merge_key = static_cast<uint64_t>(mv->as_int());
    }
    core::Result<void> res = core::Result<void>::success();
    if (const auto* ev = params.find("entity")) {
        auto e = parse_entity_val(*ev, doc_res.value()->world().id());
        if (!e) {
            return e.error();
        }
        res = doc_res.value()->set_property(e.value(), std::move(comp_name), std::move(field_path),
                                            *val_v, merge_key);
    } else {
        res = doc_res.value()->set_property_on_selection(std::move(comp_name),
                                                         std::move(field_path), *val_v, merge_key);
    }
    if (!res) {
        return map_core_error(res.error());
    }
    core::JsonValue::Object out;
    out.emplace("ok", core::JsonValue(true));
    out.emplace("revision",
                core::JsonValue(static_cast<int64_t>(doc_res.value()->commands().revision())));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_tx_or_undo(EditorSession& session, const core::JsonValue& params, std::string_view mode) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be object");
    }
    auto doc_res = require_edit_doc(session, true);
    if (!doc_res) {
        return doc_res.error();
    }
    EditorDocument* doc = doc_res.value();
    if (mode == "begin") {
        std::string label = "Transaction";
        if (const auto* lv = params.find("label");
            lv && lv->is_string() && !lv->as_string().empty()) {
            label = std::string(lv->as_string());
        }
        doc->begin_transaction(std::move(label));
    } else {
        const core::Result<void> r = (mode == "commit")
                                         ? doc->commit_transaction()
                                         : ((mode == "undo") ? doc->undo() : doc->redo());
        if (!r) {
            return map_core_error(r.error());
        }
    }
    core::JsonValue::Object out;
    out.emplace("ok", core::JsonValue(true));
    out.emplace("revision", core::JsonValue(static_cast<int64_t>(doc->commands().revision())));
    out.emplace("undo_count", core::JsonValue(static_cast<int64_t>(doc->commands().undo_count())));
    out.emplace("redo_count", core::JsonValue(static_cast<int64_t>(doc->commands().redo_count())));
    out.emplace("tx_depth",
                core::JsonValue(static_cast<int64_t>(doc->commands().transaction_depth())));
    return core::JsonValue(std::move(out));
}

[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
handle_pie(EditorSession& session, const core::JsonValue& params, std::string_view mode) {
    using namespace agent_control;
    if (!params.is_object()) {
        return RpcError::make(RpcErrorCode::kInvalidParams, "'params' must be object");
    }
    if (mode == "start") {
        EditorDocument* doc = session.active_document();
        if (!doc) {
            return RpcError::make(RpcErrorCode::kNotReady, "No active document for PiE");
        }
        if (doc->commands().in_transaction()) {
            return RpcError::make(RpcErrorCode::kNotReady,
                                  "Cannot start PiE while a transaction is open");
        }
        if (auto r = session.pie().start(doc->world(), session.registry(),
                                         session.next_unique_world_id());
            !r) {
            return RpcError::make(RpcErrorCode::kNotReady, r.error().message);
        }
    } else if (mode == "stop") {
        session.pie().stop();
    } else if (mode == "step") {
        double dt = 1.0 / 60.0;
        if (const auto* dv = params.find("fixed_dt")) {
            if (!dv->is_number() || !std::isfinite(dv->as_double()) || dv->as_double() <= 0.0 ||
                dv->as_double() > 1.0) {
                return RpcError::make(RpcErrorCode::kInvalidParams, "Invalid 'fixed_dt'");
            }
            dt = dv->as_double();
        }
        uint32_t frames = 1U;
        if (const auto* fv = params.find("frames")) {
            if (!fv->is_int() || fv->as_int() < 1 || fv->as_int() > 10000) {
                return RpcError::make(RpcErrorCode::kInvalidParams, "Invalid 'frames'");
            }
            frames = static_cast<uint32_t>(fv->as_int());
        }
        if (auto r = session.pie().step(dt, frames); !r) {
            return RpcError::make(RpcErrorCode::kNotReady, r.error().message);
        }
    }
    core::JsonValue::Object out;
    out.emplace("state", core::JsonValue(static_cast<uint32_t>(session.pie().state())));
    out.emplace("step_count", core::JsonValue(static_cast<int64_t>(session.pie().step_count())));
    out.emplace("elapsed_seconds", core::JsonValue(session.pie().elapsed_seconds()));
    return core::JsonValue(std::move(out));
}

template <typename Fn>
[[nodiscard]] core::Result<core::JsonValue, agent_control::RpcError>
with_live_session(const std::shared_ptr<RpcSessionState>& state, Fn&& fn) {
    if (!state) {
        return agent_control::RpcError::make(agent_control::RpcErrorCode::kNotReady,
                                             "EditorSession has been destroyed");
    }
    if (std::this_thread::get_id() != state->owner_thread) {
        return agent_control::RpcError::make(
            agent_control::RpcErrorCode::kNotReady,
            "Editor RPC must execute on EditorSession owner thread");
    }
    std::scoped_lock lock(state->mutex);
    if (!state->session) {
        return agent_control::RpcError::make(agent_control::RpcErrorCode::kNotReady,
                                             "EditorSession has been destroyed");
    }
    return fn(*state->session);
}

template <typename Fn>
void add_rpc(agent_control::CommandRegistry& registry,
             std::vector<std::pair<std::string, uint64_t>>& out,
             const std::shared_ptr<RpcSessionState>& state, std::string name, std::string desc,
             core::JsonValue schema, Fn&& fn) {
    const uint64_t id = registry.register_method_with_id(
        agent_control::MethodSpec{.name = name,
                                  .description = std::move(desc),
                                  .input_schema = std::move(schema),
                                  .main_thread = true},
        [state, f = std::forward<Fn>(fn)](const core::JsonValue& p,
                                          const agent_control::RpcContext&) {
            return with_live_session(state, [&](EditorSession& s) { return f(s, p); });
        });
    if (id != 0U) {
        out.emplace_back(std::move(name), id);
    }
}

void register_doc_rpc_methods(agent_control::CommandRegistry& registry,
                              const std::shared_ptr<RpcSessionState>& state,
                              std::vector<std::pair<std::string, uint64_t>>& out) {
    add_rpc(registry, out, state, "editor.open",
            "Opens a scene JSON file or payload as active EditorDocument.",
            make_schema({{"path", "string"}, {"name", "string"}}), handle_open);
    add_rpc(registry, out, state, "editor.save",
            "Saves active EditorDocument to disk or returns JSON.",
            make_schema({{"path", "string"}}), handle_save);
    add_rpc(registry, out, state, "editor.spawn_entity",
            "Spawns a named entity via Undoable SpawnEntityCommand.",
            make_schema({{"name", "string"}}), handle_spawn);
    add_rpc(registry, out, state, "editor.delete_entity",
            "Deletes an entity subtree with handle-preserving undo.",
            make_schema({{"entity", "object"}}, {"entity"}), handle_delete);
    add_rpc(registry, out, state, "editor.select", "Updates active document entity selection.",
            make_schema({}), handle_select);
    add_rpc(registry, out, state, "editor.get_inspector_dom",
            "Builds toolkit-agnostic InspectorDom for active selection.", make_schema({}),
            handle_get_inspector);
    add_rpc(registry, out, state, "editor.set_property",
            "Mutates a reflected property through CommandStack.", make_schema({}),
            handle_set_property);
}

void register_tx_and_pie_rpc_methods(agent_control::CommandRegistry& registry,
                                     const std::shared_ptr<RpcSessionState>& state,
                                     std::vector<std::pair<std::string, uint64_t>>& out) {
    auto tx_mode = [](const char* m) {
        return
            [m](EditorSession& s, const core::JsonValue& p) { return handle_tx_or_undo(s, p, m); };
    };
    auto pie_mode = [](const char* m) {
        return [m](EditorSession& s, const core::JsonValue& p) { return handle_pie(s, p, m); };
    };
    add_rpc(registry, out, state, "editor.begin_tx", "Begins transaction scope.", make_schema({}),
            tx_mode("begin"));
    add_rpc(registry, out, state, "editor.commit_tx", "Commits open transaction.", make_schema({}),
            tx_mode("commit"));
    add_rpc(registry, out, state, "editor.undo", "Undoes top editor command.", make_schema({}),
            tx_mode("undo"));
    add_rpc(registry, out, state, "editor.redo", "Redoes reverted editor command.", make_schema({}),
            tx_mode("redo"));
    add_rpc(registry, out, state, "editor.pie_start", "Starts Play-in-Editor snapshot.",
            make_schema({}), pie_mode("start"));
    add_rpc(registry, out, state, "editor.pie_stop", "Stops Play-in-Editor.", make_schema({}),
            pie_mode("stop"));
    add_rpc(registry, out, state, "editor.pie_step", "Steps Play-in-Editor simulation.",
            make_schema({}), pie_mode("step"));
}

} // namespace

std::vector<std::pair<std::string, uint64_t>>
register_editor_rpc_methods(agent_control::CommandRegistry& registry,
                            const std::shared_ptr<RpcSessionState>& session_state) {
    std::vector<std::pair<std::string, uint64_t>> bindings;
    bindings.reserve(14U);
    register_doc_rpc_methods(registry, session_state, bindings);
    register_tx_and_pie_rpc_methods(registry, session_state, bindings);
    return bindings;
}

void unregister_editor_rpc_methods(agent_control::CommandRegistry& registry,
                                   std::span<const std::pair<std::string, uint64_t>> bindings) {
    for (const auto& [name, id] : bindings) {
        (void)registry.unregister_method_if_id(name, id);
    }
}

} // namespace astral::editor_core::detail
