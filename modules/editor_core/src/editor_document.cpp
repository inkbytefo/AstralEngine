#include "astral/editor_core/editor_document.hpp"

#include "astral/editor_core/scene_serializer.hpp"
#include "astral/world/components.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <utility>

namespace astral::editor_core {

namespace {

[[nodiscard]] std::FILE* open_exclusive_binary(const std::filesystem::path& path) noexcept {
#ifdef _WIN32
    std::FILE* fp = nullptr;
    if (_wfopen_s(&fp, path.c_str(), L"wbx") != 0) {
        return nullptr;
    }
    return fp;
#else
    return std::fopen(path.c_str(), "wbx");
#endif
}

[[nodiscard]] core::Result<std::filesystem::path>
write_unique_temp_file(const std::filesystem::path& target_p, std::string_view data) {
    const uint64_t stamp =
        static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
    for (uint32_t attempt = 0U; attempt < 64U; ++attempt) {
        const std::filesystem::path cand{target_p.string() + ".astral_tmp." +
                                         std::to_string(stamp) + "." + std::to_string(attempt)};
        std::FILE* fp = open_exclusive_binary(cand);
        if (!fp) {
            continue;
        }
        const bool wrote =
            data.empty() || std::fwrite(data.data(), 1U, data.size(), fp) == data.size();
        const bool flushed = std::fflush(fp) == 0;
        const bool closed = std::fclose(fp) == 0;
        if (!wrote || !flushed || !closed) {
            std::error_code ec;
            std::filesystem::remove(cand, ec);
            return core::Error::make(core::ErrorCode::IoError,
                                     "Failed writing temp scene file: " + cand.string());
        }
        return cand;
    }
    return core::Error::make(core::ErrorCode::IoError,
                             "Failed creating exclusive temp file for save");
}

} // namespace

EditorDocument::EditorDocument(const core::TypeRegistry& registry, std::string name,
                               world::WorldId explicit_world_id)
    : name_(std::move(name)), registry_(registry),
      authoring_world_(std::make_unique<world::World>(nullptr, explicit_world_id)) {
    auto snap = serialize_world_json(*authoring_world_, registry_);
    saved_snapshot_json_ =
        snap ? std::move(snap.value()) : core::JsonValue(core::JsonValue::Object{});
}

EditorDocument::~EditorDocument() {
    if (authoring_world_) {
        commands_.clear(*authoring_world_);
    }
    authoring_world_.reset();
}

void EditorDocument::select(std::span<const world::Entity> entities) {
    std::vector<world::Entity> next_sel;
    next_sel.reserve(entities.size());
    for (const world::Entity e : entities) {
        if (authoring_world_->is_alive(e)) {
            bool dup = false;
            for (const world::Entity ex : next_sel) {
                if (ex == e) {
                    dup = true;
                    break;
                }
            }
            if (!dup) {
                next_sel.push_back(e);
            }
        }
    }
    selection_ = std::move(next_sel);
}

void EditorDocument::clear_selection() noexcept {
    selection_.clear();
}

void EditorDocument::prune_dead_selection() {
    for (auto it = selection_.begin(); it != selection_.end();) {
        if (!authoring_world_->is_alive(*it)) {
            it = selection_.erase(it);
        } else {
            ++it;
        }
    }
}

core::Result<world::Entity> EditorDocument::spawn_entity(std::string name, world::Entity parent) {
    world::Entity out{};
    auto cmd = make_spawn_entity_command(std::move(name), parent, &out);
    if (auto r = commands_.execute(std::move(cmd), *authoring_world_, registry_); !r) {
        return r.error();
    }
    return out;
}

core::Result<void> EditorDocument::delete_entity(world::Entity entity) {
    auto cmd = make_delete_entity_command(entity);
    if (auto r = commands_.execute(std::move(cmd), *authoring_world_, registry_); !r) {
        return r.error();
    }
    prune_dead_selection();
    return core::Result<void>::success();
}

core::Result<void> EditorDocument::add_component(world::Entity entity, std::string component_name,
                                                 core::JsonValue initial_json) {
    auto cmd =
        make_add_component_command(entity, std::move(component_name), std::move(initial_json));
    return commands_.execute(std::move(cmd), *authoring_world_, registry_);
}

core::Result<void> EditorDocument::remove_component(world::Entity entity,
                                                    std::string component_name) {
    auto cmd = make_remove_component_command(entity, std::move(component_name));
    return commands_.execute(std::move(cmd), *authoring_world_, registry_);
}

core::Result<void> EditorDocument::set_property(world::Entity entity, std::string component_name,
                                                std::string field_path, core::JsonValue new_value,
                                                uint64_t merge_key) {
    auto cmd = make_set_property_command(entity, std::move(component_name), std::move(field_path),
                                         std::move(new_value), merge_key);
    return commands_.execute(std::move(cmd), *authoring_world_, registry_);
}

core::Result<void> EditorDocument::set_property_on_selection(std::string component_name,
                                                             std::string field_path,
                                                             core::JsonValue new_value,
                                                             uint64_t merge_key) {
    prune_dead_selection();
    std::vector<world::Entity> targets;
    for (const world::Entity e : selection_) {
        const world::ComponentId cid = authoring_world_->find_component_id_by_name(component_name);
        if (cid != world::kInvalidComponentId && authoring_world_->has_raw(e, cid)) {
            targets.push_back(e);
        }
    }
    if (targets.empty()) {
        return core::Error::make(core::ErrorCode::NotFound,
                                 "No selected entity carries component: " + component_name);
    }
    if (targets.size() == 1U) {
        return set_property(targets.front(), std::move(component_name), std::move(field_path),
                            std::move(new_value), merge_key);
    }
    ScopedTransaction tx(commands_, *authoring_world_, registry_, "Set Property on Selection");
    for (const world::Entity e : targets) {
        if (auto r = set_property(e, component_name, field_path, new_value, 0U); !r) {
            return r.error();
        }
    }
    return tx.commit();
}

core::Result<void> EditorDocument::reparent(world::Entity child, world::Entity new_parent) {
    auto cmd = make_reparent_command(child, new_parent);
    return commands_.execute(std::move(cmd), *authoring_world_, registry_);
}

void EditorDocument::begin_transaction(std::string label) {
    commands_.begin_transaction(std::move(label));
}

core::Result<void> EditorDocument::commit_transaction() {
    return commands_.commit_transaction(*authoring_world_);
}

core::Result<void> EditorDocument::rollback_transaction() {
    auto r = commands_.rollback_transaction(*authoring_world_, registry_);
    prune_dead_selection();
    return r;
}

core::Result<void> EditorDocument::undo() {
    auto r = commands_.undo(*authoring_world_, registry_);
    if (r.ok()) {
        prune_dead_selection();
    }
    return r;
}

core::Result<void> EditorDocument::redo() {
    auto r = commands_.redo(*authoring_world_, registry_);
    if (r.ok()) {
        prune_dead_selection();
    }
    return r;
}

bool EditorDocument::is_dirty() const noexcept {
    return commands_.in_transaction() || commands_.revision() != saved_revision_;
}

core::Result<void> EditorDocument::mark_saved() {
    if (commands_.in_transaction()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Cannot mark saved while a transaction is open");
    }
    auto snap = serialize_world_json(*authoring_world_, registry_);
    if (!snap) {
        return snap.error();
    }
    saved_snapshot_json_ = std::move(snap.value());
    saved_revision_ = commands_.revision();
    commands_.seal_merge_boundary();
    return core::Result<void>::success();
}

core::Result<core::JsonValue> EditorDocument::save_to_json() {
    if (commands_.in_transaction()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Cannot save while a transaction is open");
    }
    auto snap = serialize_world_json(*authoring_world_, registry_);
    if (!snap) {
        return snap.error();
    }
    saved_snapshot_json_ = snap.value();
    saved_revision_ = commands_.revision();
    commands_.seal_merge_boundary();
    return snap.value();
}

core::Result<void> EditorDocument::save_to_file(std::string_view path) {
    if (path.empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Save path must not be empty");
    }
    if (commands_.in_transaction()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Cannot save while a transaction is open");
    }
    auto snap = serialize_world_json(*authoring_world_, registry_);
    if (!snap) {
        return snap.error();
    }
    const std::string dumped = core::dump_json(snap.value(), true);
    const std::filesystem::path target_p{std::string(path)};
    auto temp_res = write_unique_temp_file(target_p, dumped);
    if (!temp_res) {
        return temp_res.error();
    }
    const std::filesystem::path temp_p = std::move(temp_res.value());
    std::error_code ec;
    std::filesystem::rename(temp_p, target_p, ec);
    if (ec) {
        std::error_code rm_ec;
        std::filesystem::remove(temp_p, rm_ec);
        return core::Error::make(core::ErrorCode::IoError,
                                 "Failed replacing scene file: " + ec.message());
    }
    file_path_ = std::string(path);
    saved_snapshot_json_ = std::move(snap.value());
    saved_revision_ = commands_.revision();
    commands_.seal_merge_boundary();
    return core::Result<void>::success();
}

core::Result<void> EditorDocument::load_from_json(const core::JsonValue& doc,
                                                  world::WorldId explicit_world_id) {
    const world::WorldId prev_id = authoring_world_ ? authoring_world_->id() : 0U;
    world::WorldId target_id = explicit_world_id;
    if (target_id != 0U && target_id == prev_id) {
        target_id = (prev_id == 0xFFFFFFFFU) ? 1U : (prev_id + 1U);
    }
    auto fresh_world = std::make_unique<world::World>(nullptr, target_id);
    if (prev_id != 0U && fresh_world->id() == prev_id) {
        const world::WorldId alt_id = (prev_id == 0xFFFFFFFFU) ? 1U : (prev_id + 1U);
        fresh_world = std::make_unique<world::World>(nullptr, alt_id);
    }
    if (auto r = deserialize_world_json(doc, *fresh_world, registry_); !r) {
        return r.error();
    }
    auto fresh_snap = serialize_world_json(*fresh_world, registry_);
    if (!fresh_snap) {
        return fresh_snap.error();
    }
    if (authoring_world_) {
        commands_.clear(*authoring_world_);
    }
    authoring_world_ = std::move(fresh_world);
    selection_.clear();
    saved_snapshot_json_ = std::move(fresh_snap.value());
    saved_revision_ = commands_.revision();
    commands_.seal_merge_boundary();
    return core::Result<void>::success();
}

core::Result<void> EditorDocument::load_from_file(std::string_view path,
                                                  world::WorldId explicit_world_id) {
    if (path.empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Load path must not be empty");
    }
    std::ifstream ifs{std::string(path), std::ios::binary};
    if (!ifs.is_open()) {
        return core::Error::make(core::ErrorCode::NotFound,
                                 "Scene file not found: " + std::string(path));
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    auto parsed = core::parse_json(oss.str());
    if (!parsed) {
        return parsed.error();
    }
    if (auto r = load_from_json(parsed.value(), explicit_world_id); !r) {
        return r.error();
    }
    file_path_ = std::string(path);
    return core::Result<void>::success();
}

core::Result<core::JsonValue> EditorDocument::diff_since_save() const {
    auto cur = serialize_world_json(*authoring_world_, registry_);
    if (!cur) {
        return cur.error();
    }
    return compute_rfc6902_diff(saved_snapshot_json_, cur.value());
}

InspectorDom EditorDocument::build_inspector() const {
    return build_inspector_dom(*authoring_world_, registry_, selection_, commands_.revision());
}

std::vector<PropertyPatch> EditorDocument::refresh_inspector(InspectorDom& out_dom) {
    InspectorDom next = build_inspector();
    std::vector<PropertyPatch> patches;
    if (has_cached_dom_) {
        patches = diff_inspector_dom(cached_dom_, next);
    } else {
        patches = diff_inspector_dom(InspectorDom{}, next);
    }
    cached_dom_ = next;
    has_cached_dom_ = true;
    out_dom = std::move(next);
    return patches;
}

} // namespace astral::editor_core
