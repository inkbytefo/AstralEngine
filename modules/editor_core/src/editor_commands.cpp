#include "astral/editor_core/command_stack.hpp"
#include "astral/world/components.hpp"

#include "reflect_property_ops.hpp"

#include <limits>
#include <utility>
#include <vector>

namespace astral::editor_core {

namespace {

[[nodiscard]] bool is_hierarchy_internal_component(std::string_view name) noexcept {
    return name == "ChildOf" || name == "Children" || name == "HierarchyDepth" ||
           name == "WorldTransform";
}

[[nodiscard]] core::Result<void>
prevalidate_subtree_restore(const world::World& world, const core::TypeRegistry& registry,
                            std::span<const EntitySnapshot> snapshots) {
    if (snapshots.empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "No deleted snapshot");
    }
    for (const EntitySnapshot& snap : snapshots) {
        if (!world.is_slot_reserved(snap.entity)) {
            return core::Error::make(core::ErrorCode::InternalError,
                                     "Reserved slot no longer matches deleted generation");
        }
        for (const ComponentSnapshot& cs : snap.components) {
            if (!is_hierarchy_internal_component(cs.type_name) &&
                !registry.find_by_name(cs.type_name)) {
                return core::Error::make(core::ErrorCode::NotFound,
                                         "Missing TypeDescriptor for restore: " + cs.type_name);
            }
        }
    }
    return core::Result<void>::success();
}

void rollback_restored_entities(world::World& world,
                                std::span<const world::Entity> restored) noexcept {
    for (auto it = restored.rbegin(); it != restored.rend(); ++it) {
        if (world.is_alive(*it)) {
            (void)world.despawn(*it, true);
        }
    }
}

[[nodiscard]] core::Result<void> restore_entity_components(world::World& world,
                                                           const core::TypeRegistry& registry,
                                                           const EntitySnapshot& snap) {
    bool has_local_tf = false;
    for (const ComponentSnapshot& cs : snap.components) {
        if (is_hierarchy_internal_component(cs.type_name)) {
            continue;
        }
        if (cs.type_name == "LocalTransform") {
            has_local_tf = true;
        }
        const core::TypeDescriptor* td = registry.find_by_name(cs.type_name);
        if (!td) {
            return core::Error::make(core::ErrorCode::NotFound,
                                     "Unknown reflected component: " + cs.type_name);
        }
        const world::ComponentId cid = detail::ensure_reflected_component_registered(world, *td);
        if (cid == world::kInvalidComponentId) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Component layout conflict: " + cs.type_name);
        }
        void* dst = world.add_raw(snap.entity, cid, nullptr);
        if (!dst) {
            return core::Error::make(core::ErrorCode::InternalError,
                                     "Failed allocating restored component");
        }
        if (auto rr = detail::restore_component_binary(*td, dst, cs.binary_data, registry, false);
            !rr) {
            return rr.error();
        }
    }
    if (has_local_tf) {
        (void)world.add<world::WorldTransform>(snap.entity, {});
    }
    return core::Result<void>::success();
}

[[nodiscard]] size_t find_sibling_index(const world::World& world, world::Entity parent,
                                        world::Entity child) noexcept {
    if (!parent.is_valid()) {
        return std::numeric_limits<size_t>::max();
    }
    if (const auto* ch = world.get<world::Children>(parent)) {
        for (size_t i = 0U; i < ch->list.size(); ++i) {
            if (ch->list[i] == child) {
                return i;
            }
        }
    }
    return std::numeric_limits<size_t>::max();
}

class SpawnEntityCommand final : public IEditorCommand {
public:
    SpawnEntityCommand(std::string name, world::Entity parent, world::Entity* out_entity)
        : name_(std::move(name)), parent_(parent), out_entity_(out_entity) {}

    [[nodiscard]] std::string_view label() const noexcept override { return "Spawn Entity"; }

    [[nodiscard]] core::Result<void> apply(world::World& world,
                                           const core::TypeRegistry& /*registry*/) override {
        const bool was_reserved = entity_.is_valid();
        if (!was_reserved) {
            entity_ = world.spawn();
        } else if (!world.restore_reserved(entity_)) {
            return core::Error::make(core::ErrorCode::InternalError,
                                     "Failed restoring reserved spawned entity");
        }
        auto fail_spawn = [&](core::Error err) -> core::Result<void> {
            if (world.is_alive(entity_)) {
                (void)world.despawn(entity_, was_reserved);
            }
            if (!was_reserved) {
                entity_ = world::Entity{};
            }
            return err;
        };
        if (parent_.is_valid() &&
            (!world.is_alive(parent_) || !world.set_parent(entity_, parent_))) {
            return fail_spawn(core::Error::make(core::ErrorCode::InvalidArgument,
                                                "Invalid parent entity for SpawnEntityCommand"));
        }
        if (!name_.empty() && (!world.add<world::Name>(entity_, {name_}) ||
                               !world.is_alive(entity_) || !world.has<world::Name>(entity_))) {
            return fail_spawn(core::Error::make(core::ErrorCode::InternalError,
                                                "Failed attaching Name during SpawnEntityCommand"));
        }
        if (!world.add<world::LocalTransform>(entity_, {}) || !world.is_alive(entity_) ||
            !world.has<world::LocalTransform>(entity_)) {
            return fail_spawn(
                core::Error::make(core::ErrorCode::InternalError,
                                  "Failed attaching LocalTransform during SpawnEntityCommand"));
        }
        if (!world.add<world::WorldTransform>(entity_, {}) || !world.is_alive(entity_) ||
            !world.has<world::WorldTransform>(entity_)) {
            return fail_spawn(
                core::Error::make(core::ErrorCode::InternalError,
                                  "Failed attaching WorldTransform during SpawnEntityCommand"));
        }
        world.propagate_transforms();
        is_spawned_ = true;
        if (out_entity_) {
            *out_entity_ = entity_;
            out_entity_ = nullptr;
        }
        return core::Result<void>::success();
    }

    [[nodiscard]] core::Result<void> revert(world::World& world,
                                            const core::TypeRegistry& /*registry*/) override {
        if (!entity_.is_valid() || !world.is_alive(entity_)) {
            return core::Error::make(core::ErrorCode::NotFound, "Spawned entity no longer alive");
        }
        if (const auto* ch = world.get<world::Children>(entity_); ch && !ch->list.empty()) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Cannot undo SpawnEntity while entity has attached children");
        }
        if (!world.despawn(entity_, true)) {
            return core::Error::make(core::ErrorCode::InternalError,
                                     "Failed despawning spawned entity");
        }
        is_spawned_ = false;
        return core::Result<void>::success();
    }

    void on_discard(world::World& world) noexcept override {
        if (entity_.is_valid() && !is_spawned_) {
            world.release_reserved(entity_);
        }
    }

private:
    std::string name_;
    world::Entity parent_{};
    world::Entity* out_entity_ = nullptr;
    world::Entity entity_{};
    bool is_spawned_ = false;
};

class DeleteEntityCommand final : public IEditorCommand {
public:
    explicit DeleteEntityCommand(world::Entity root) : root_(root) {}

    [[nodiscard]] std::string_view label() const noexcept override { return "Delete Entity"; }

    [[nodiscard]] core::Result<void> apply(world::World& world,
                                           const core::TypeRegistry& registry) override {
        if (!world.is_alive(root_)) {
            return core::Error::make(core::ErrorCode::NotFound, "Entity to delete is not alive");
        }
        auto cap = detail::capture_entity_subtree(world, registry, root_);
        if (!cap) {
            return cap.error();
        }
        snapshots_ = std::move(cap.value());
        if (snapshots_.empty()) {
            return core::Error::make(core::ErrorCode::NotFound, "Failed capturing entity subtree");
        }
        if (!world.despawn(root_, true)) {
            snapshots_.clear();
            return core::Error::make(core::ErrorCode::InternalError, "Failed despawning entity");
        }
        is_deleted_ = true;
        return core::Result<void>::success();
    }

    [[nodiscard]] core::Result<void> revert(world::World& world,
                                            const core::TypeRegistry& registry) override {
        if (!is_deleted_) {
            return core::Error::make(core::ErrorCode::InvalidArgument, "No deleted snapshot");
        }
        if (auto pre = prevalidate_subtree_restore(world, registry, snapshots_); !pre) {
            return pre.error();
        }
        std::vector<world::Entity> restored;
        restored.reserve(snapshots_.size());
        for (const EntitySnapshot& snap : snapshots_) {
            if (!world.restore_reserved(snap.entity)) {
                rollback_restored_entities(world, restored);
                return core::Error::make(core::ErrorCode::InternalError,
                                         "Failed restoring entity handle during undo");
            }
            restored.push_back(snap.entity);
            if (auto r = restore_entity_components(world, registry, snap); !r) {
                rollback_restored_entities(world, restored);
                return r.error();
            }
        }
        for (const EntitySnapshot& snap : snapshots_) {
            if (snap.parent.is_valid() &&
                (!world.is_alive(snap.parent) ||
                 !world.set_parent_at(snap.entity, snap.parent, snap.sibling_index))) {
                rollback_restored_entities(world, restored);
                return core::Error::make(core::ErrorCode::InternalError,
                                         "Failed restoring parent link during delete undo");
            }
        }
        world.propagate_transforms();
        is_deleted_ = false;
        return core::Result<void>::success();
    }

    void on_discard(world::World& world) noexcept override {
        if (is_deleted_) {
            for (const EntitySnapshot& snap : snapshots_) {
                world.release_reserved(snap.entity);
            }
        }
    }

private:
    world::Entity root_{};
    std::vector<EntitySnapshot> snapshots_;
    bool is_deleted_ = false;
};

class AddComponentCommand final : public IEditorCommand {
public:
    AddComponentCommand(world::Entity entity, std::string component_name, core::JsonValue initial)
        : entity_(entity), component_name_(std::move(component_name)),
          initial_(std::move(initial)) {}

    [[nodiscard]] std::string_view label() const noexcept override { return "Add Component"; }

    [[nodiscard]] core::Result<void> apply(world::World& world,
                                           const core::TypeRegistry& registry) override {
        if (!world.is_alive(entity_)) {
            return core::Error::make(core::ErrorCode::NotFound, "Target entity is not alive");
        }
        const core::TypeDescriptor* td = registry.find_by_name(component_name_);
        if (!td) {
            return core::Error::make(core::ErrorCode::NotFound,
                                     "Unknown reflected component: " + component_name_);
        }
        const world::ComponentId cid = detail::ensure_reflected_component_registered(world, *td);
        if (cid == world::kInvalidComponentId) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Component layout conflict: " + component_name_);
        }
        if (world.has_raw(entity_, cid)) {
            return core::Error::make(core::ErrorCode::AlreadyExists,
                                     "Entity already has component: " + component_name_);
        }
        void* raw = world.add_raw(entity_, cid, nullptr);
        if (!raw) {
            return core::Error::make(core::ErrorCode::InternalError, "Failed adding component");
        }
        if (has_binary_snapshot_) {
            if (auto r =
                    detail::restore_component_binary(*td, raw, binary_snapshot_, registry, false);
                !r) {
                (void)world.remove_raw(entity_, cid);
                return r.error();
            }
        } else if (initial_.is_object()) {
            if (auto r = detail::write_component_from_json(*td, raw, initial_, registry); !r) {
                (void)world.remove_raw(entity_, cid);
                return r.error();
            }
        }
        if (component_name_ == "LocalTransform" && !world.has<world::WorldTransform>(entity_)) {
            (void)world.add<world::WorldTransform>(entity_, {});
            added_world_transform_ = true;
        }
        world.propagate_transforms();
        return core::Result<void>::success();
    }

    [[nodiscard]] core::Result<void> revert(world::World& world,
                                            const core::TypeRegistry& registry) override {
        if (!world.is_alive(entity_)) {
            return core::Error::make(core::ErrorCode::NotFound, "Target entity is not alive");
        }
        const core::TypeDescriptor* td = registry.find_by_name(component_name_);
        const world::ComponentId cid = td ? detail::find_verified_reflected_component_id(world, *td)
                                          : world::kInvalidComponentId;
        if (!td || cid == world::kInvalidComponentId || !world.has_raw(entity_, cid)) {
            return core::Error::make(core::ErrorCode::NotFound,
                                     "Component missing during AddComponent revert");
        }
        if (auto* raw = world.get_mut_raw(entity_, cid)) {
            auto bin = detail::capture_component_binary(*td, raw, registry, false);
            if (!bin) {
                return bin.error();
            }
            binary_snapshot_ = std::move(bin.value());
            has_binary_snapshot_ = true;
        }
        (void)world.remove_raw(entity_, cid);
        if (added_world_transform_) {
            (void)world.remove<world::WorldTransform>(entity_);
            added_world_transform_ = false;
        }
        world.propagate_transforms();
        return core::Result<void>::success();
    }

private:
    world::Entity entity_{};
    std::string component_name_;
    core::JsonValue initial_;
    std::vector<uint8_t> binary_snapshot_;
    bool has_binary_snapshot_ = false;
    bool added_world_transform_ = false;
};

class RemoveComponentCommand final : public IEditorCommand {
public:
    RemoveComponentCommand(world::Entity entity, std::string component_name)
        : entity_(entity), component_name_(std::move(component_name)) {}

    [[nodiscard]] std::string_view label() const noexcept override { return "Remove Component"; }

    [[nodiscard]] core::Result<void> apply(world::World& world,
                                           const core::TypeRegistry& registry) override {
        if (!world.is_alive(entity_)) {
            return core::Error::make(core::ErrorCode::NotFound, "Target entity is not alive");
        }
        const core::TypeDescriptor* td = registry.find_by_name(component_name_);
        const world::ComponentId cid = td ? detail::find_verified_reflected_component_id(world, *td)
                                          : world::kInvalidComponentId;
        if (!td || cid == world::kInvalidComponentId || !world.has_raw(entity_, cid)) {
            return core::Error::make(core::ErrorCode::NotFound,
                                     "Component missing on entity: " + component_name_);
        }
        auto bin =
            detail::capture_component_binary(*td, world.get_mut_raw(entity_, cid), registry, false);
        if (!bin) {
            return bin.error();
        }
        binary_snapshot_ = std::move(bin.value());
        (void)world.remove_raw(entity_, cid);
        if (component_name_ == "LocalTransform") {
            removed_world_transform_ = world.remove<world::WorldTransform>(entity_);
        }
        world.propagate_transforms();
        return core::Result<void>::success();
    }

    [[nodiscard]] core::Result<void> revert(world::World& world,
                                            const core::TypeRegistry& registry) override {
        if (!world.is_alive(entity_)) {
            return core::Error::make(core::ErrorCode::NotFound, "Target entity is not alive");
        }
        const core::TypeDescriptor* td = registry.find_by_name(component_name_);
        if (!td) {
            return core::Error::make(core::ErrorCode::NotFound, "Unknown component type");
        }
        const world::ComponentId cid = detail::ensure_reflected_component_registered(world, *td);
        if (cid == world::kInvalidComponentId) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Component layout conflict: " + component_name_);
        }
        void* raw = world.add_raw(entity_, cid, nullptr);
        if (!raw) {
            return core::Error::make(core::ErrorCode::InternalError,
                                     "Failed re-adding removed component");
        }
        if (auto r = detail::restore_component_binary(*td, raw, binary_snapshot_, registry, false);
            !r) {
            (void)world.remove_raw(entity_, cid);
            return r.error();
        }
        if (component_name_ == "LocalTransform" &&
            (removed_world_transform_ || !world.has<world::WorldTransform>(entity_))) {
            (void)world.add<world::WorldTransform>(entity_, {});
        }
        world.propagate_transforms();
        return core::Result<void>::success();
    }

private:
    world::Entity entity_{};
    std::string component_name_;
    std::vector<uint8_t> binary_snapshot_;
    bool removed_world_transform_ = false;
};

class SetPropertyCommand final : public IEditorCommand {
public:
    SetPropertyCommand(world::Entity entity, std::string component_name, std::string field_path,
                       core::JsonValue new_value, uint64_t merge_key)
        : entity_(entity), component_name_(std::move(component_name)),
          field_path_(std::move(field_path)), new_value_(std::move(new_value)),
          merge_key_(merge_key) {}

    [[nodiscard]] std::string_view label() const noexcept override { return "Set Property"; }
    [[nodiscard]] uint64_t merge_key() const noexcept override { return merge_key_; }
    [[nodiscard]] bool is_noop() const noexcept override { return is_noop_; }

    [[nodiscard]] core::Result<void> apply(world::World& world,
                                           const core::TypeRegistry& registry) override {
        if (!world.is_alive(entity_)) {
            return core::Error::make(core::ErrorCode::NotFound, "Entity is not alive");
        }
        const core::TypeDescriptor* td = registry.find_by_name(component_name_);
        const world::ComponentId cid = td ? detail::find_verified_reflected_component_id(world, *td)
                                          : world::kInvalidComponentId;
        void* raw =
            (td && cid != world::kInvalidComponentId) ? world.get_mut_raw(entity_, cid) : nullptr;
        if (!td || !raw) {
            return core::Error::make(core::ErrorCode::NotFound,
                                     "Component not found on entity: " + component_name_);
        }
        if (!has_snapshot_) {
            auto old_snap = detail::capture_component_binary(*td, raw, registry, false);
            if (!old_snap) {
                return old_snap.error();
            }
            if (auto wres =
                    detail::write_field_path_from_json(*td, raw, field_path_, new_value_, registry,
                                                       detail::PropertyWriteMode::Authoring);
                !wres) {
                return wres.error();
            }
            auto new_snap = detail::capture_component_binary(*td, raw, registry, false);
            if (!new_snap) {
                (void)detail::restore_component_binary(*td, raw, old_snap.value(), registry, false);
                return new_snap.error();
            }
            old_comp_bin_ = std::move(old_snap.value());
            new_comp_bin_ = std::move(new_snap.value());
            has_snapshot_ = true;
            is_noop_ = (new_comp_bin_ == old_comp_bin_);
        } else {
            if (auto r = detail::restore_component_binary(*td, raw, new_comp_bin_, registry, false);
                !r) {
                return r.error();
            }
        }
        world.propagate_transforms();
        return core::Result<void>::success();
    }

    [[nodiscard]] core::Result<void> revert(world::World& world,
                                            const core::TypeRegistry& registry) override {
        if (!has_snapshot_ || !world.is_alive(entity_)) {
            return core::Error::make(core::ErrorCode::NotFound,
                                     "Cannot revert property on missing entity");
        }
        const core::TypeDescriptor* td = registry.find_by_name(component_name_);
        const world::ComponentId cid = td ? detail::find_verified_reflected_component_id(world, *td)
                                          : world::kInvalidComponentId;
        void* raw =
            (td && cid != world::kInvalidComponentId) ? world.get_mut_raw(entity_, cid) : nullptr;
        if (!td || !raw) {
            return core::Error::make(core::ErrorCode::NotFound, "Component missing on revert");
        }
        if (auto r = detail::restore_component_binary(*td, raw, old_comp_bin_, registry, false);
            !r) {
            return r.error();
        }
        world.propagate_transforms();
        return core::Result<void>::success();
    }

    bool try_merge_in_transaction(const IEditorCommand& next) override {
        const auto* other = dynamic_cast<const SetPropertyCommand*>(&next);
        if (!other || !other->has_snapshot_ || other->entity_ != entity_ ||
            other->component_name_ != component_name_ || other->field_path_ != field_path_) {
            return false;
        }
        new_value_ = other->new_value_;
        new_comp_bin_ = other->new_comp_bin_;
        is_noop_ = (new_comp_bin_ == old_comp_bin_);
        return true;
    }

    bool try_merge(const IEditorCommand& next) override {
        if (merge_key_ == 0U || next.merge_key() != merge_key_) {
            return false;
        }
        return try_merge_in_transaction(next);
    }

private:
    world::Entity entity_{};
    std::string component_name_;
    std::string field_path_;
    core::JsonValue new_value_;
    std::vector<uint8_t> old_comp_bin_;
    std::vector<uint8_t> new_comp_bin_;
    uint64_t merge_key_ = 0U;
    bool has_snapshot_ = false;
    bool is_noop_ = false;
};

class ReparentCommand final : public IEditorCommand {
public:
    ReparentCommand(world::Entity child, world::Entity new_parent)
        : child_(child), new_parent_(new_parent) {}

    [[nodiscard]] std::string_view label() const noexcept override { return "Reparent Entity"; }
    [[nodiscard]] bool is_noop() const noexcept override { return is_noop_; }

    [[nodiscard]] core::Result<void> apply(world::World& world,
                                           const core::TypeRegistry& /*registry*/) override {
        if (!world.is_alive(child_)) {
            return core::Error::make(core::ErrorCode::NotFound, "Child entity is not alive");
        }
        if (!captured_old_) {
            if (const auto* co = world.get<world::ChildOf>(child_)) {
                old_parent_ = co->parent;
                old_sibling_index_ = find_sibling_index(world, old_parent_, child_);
            }
            captured_old_ = true;
            is_noop_ = (old_parent_ == new_parent_);
        }
        if (is_noop_) {
            return core::Result<void>::success();
        }
        const bool ok = new_parent_.is_valid() ? world.set_parent(child_, new_parent_)
                                               : world.clear_parent(child_);
        if (!ok) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Invalid reparent operation (cycle or dead parent)");
        }
        world.propagate_transforms();
        return core::Result<void>::success();
    }

    [[nodiscard]] core::Result<void> revert(world::World& world,
                                            const core::TypeRegistry& /*registry*/) override {
        if (!world.is_alive(child_)) {
            return core::Error::make(core::ErrorCode::NotFound, "Child entity is not alive");
        }
        if (is_noop_) {
            return core::Result<void>::success();
        }
        const bool ok = old_parent_.is_valid()
                            ? world.set_parent_at(child_, old_parent_, old_sibling_index_)
                            : world.clear_parent(child_);
        if (!ok) {
            return core::Error::make(core::ErrorCode::InternalError, "Failed reverting reparent");
        }
        world.propagate_transforms();
        return core::Result<void>::success();
    }

private:
    world::Entity child_{};
    world::Entity new_parent_{};
    world::Entity old_parent_{};
    size_t old_sibling_index_ = std::numeric_limits<size_t>::max();
    bool captured_old_ = false;
    bool is_noop_ = false;
};

} // namespace

std::unique_ptr<IEditorCommand> make_spawn_entity_command(std::string name, world::Entity parent,
                                                          world::Entity* out_entity) {
    return std::make_unique<SpawnEntityCommand>(std::move(name), parent, out_entity);
}

std::unique_ptr<IEditorCommand> make_delete_entity_command(world::Entity root) {
    return std::make_unique<DeleteEntityCommand>(root);
}

std::unique_ptr<IEditorCommand> make_add_component_command(world::Entity entity,
                                                           std::string component_name,
                                                           core::JsonValue initial_json) {
    return std::make_unique<AddComponentCommand>(entity, std::move(component_name),
                                                 std::move(initial_json));
}

std::unique_ptr<IEditorCommand> make_remove_component_command(world::Entity entity,
                                                              std::string component_name) {
    return std::make_unique<RemoveComponentCommand>(entity, std::move(component_name));
}

std::unique_ptr<IEditorCommand>
make_set_property_command(world::Entity entity, std::string component_name, std::string field_path,
                          core::JsonValue new_value, uint64_t merge_key) {
    return std::make_unique<SetPropertyCommand>(
        entity, std::move(component_name), std::move(field_path), std::move(new_value), merge_key);
}

std::unique_ptr<IEditorCommand> make_reparent_command(world::Entity child,
                                                      world::Entity new_parent) {
    return std::make_unique<ReparentCommand>(child, new_parent);
}

} // namespace astral::editor_core
