#include "astral/world/world.hpp"

#include <algorithm>
#include <atomic>

namespace astral::world {

namespace {

[[nodiscard]] WorldId allocate_world_id() noexcept {
    static std::atomic<WorldId> counter{1U};
    WorldId cur = counter.load(std::memory_order_relaxed);
    while (true) {
        WorldId next = cur + 1U;
        if (next == 0U) {
            next = 1U;
        }
        if (counter.compare_exchange_weak(cur, next, std::memory_order_relaxed)) {
            return cur == 0U ? 1U : cur;
        }
    }
}

[[nodiscard]] uint64_t hash_signature(const std::vector<ComponentId>& sig) noexcept {
    uint64_t h = 14695981039346656037ULL;
    for (const ComponentId cid : sig) {
        h ^= static_cast<uint64_t>(cid);
        h *= 1099511628211ULL;
    }
    return h;
}

} // namespace

World::World(core::IAllocator* allocator, WorldId explicit_id)
    : world_id_(explicit_id != 0U ? explicit_id : allocate_world_id()) {
    if (allocator) {
        allocator_ = allocator;
    } else {
        owned_allocator_ = std::make_unique<core::SystemAllocator>();
        allocator_ = owned_allocator_.get();
    }
    auto empty_arch = std::make_unique<Archetype>();
    empty_arch->id = 0U;
    archetypes_.push_back(std::move(empty_arch));
    sig_hash_to_archetypes_[hash_signature({})].push_back(0U);
    ensure_default_components();
}

World::~World() {
    archetypes_.clear();
    sparse_sets_.clear();
}

void World::ensure_default_components() {
    (void)register_component<Name>();
    (void)register_component<LocalTransform>();
    (void)register_component<WorldTransform>();
    (void)register_component<ChildOf>(StoragePolicy::Table,
                                      ComponentHooks{.on_add = &World::on_child_of_added,
                                                     .on_remove = &World::on_child_of_removed});
    (void)register_component<Children>();
    (void)register_component<HierarchyDepth>();
}

void World::advance_tick() noexcept {
    ++tick_;
    if (tick_ == 0U) {
        tick_ = 1U;
        check_change_ticks();
    } else if ((tick_ % kTickWrapThreshold) == 0U) {
        check_change_ticks();
    }
    for (auto& arch : archetypes_) {
        if (arch && arch->id != 0U) {
            arch->empty_frames = arch->entities.empty() ? (arch->empty_frames + 1U) : 0U;
        }
    }
    events_.advance_frame();
}

void World::check_change_ticks() noexcept {
    for (auto& arch : archetypes_) {
        if (!arch) {
            continue;
        }
        for (BlobColumn& col : arch->columns) {
            col.clamp_ticks(tick_);
        }
    }
    for (auto& [cid, ss] : sparse_sets_) {
        (void)cid;
        ss->clamp_ticks(tick_);
    }
}

Entity World::spawn() {
    uint32_t idx = 0U;
    if (free_head_ != Entity::kInvalidIndex) {
        idx = free_head_;
        free_head_ = entities_[idx].next_free;
        entities_[idx].next_free = Entity::kInvalidIndex;
    } else {
        idx = static_cast<uint32_t>(entities_.size());
        entities_.push_back(EntityRecord{});
    }
    EntityRecord& rec = entities_[idx];
    if (rec.generation == Entity::kInvalidGeneration) {
        rec.generation = 1U;
    }
    const Entity entity{idx, rec.generation};
    Archetype& root_arch = *archetypes_[0];
    rec.archetype_id = 0U;
    rec.row = static_cast<uint32_t>(root_arch.entities.size());
    rec.alive = true;
    rec.despawning = false;
    root_arch.entities.push_back(entity);
    ++alive_count_;
    return entity;
}

bool World::despawn(Entity entity) {
    if (!is_alive(entity) || entities_[entity.index].despawning) {
        return false;
    }
    std::vector<Entity> to_destroy;
    collect_subtree(entity, to_destroy);
    detach_from_current_parent(entity);

    // Destroy children before parents; snapshot component IDs and re-resolve live slots across
    // hooks so re-entrant spawn/add/remove/despawn never causes UAF or freelist cycles.
    for (auto it = to_destroy.rbegin(); it != to_destroy.rend(); ++it) {
        const Entity cur = *it;
        if (!is_alive(cur) || entities_[cur.index].despawning) {
            continue;
        }
        entities_[cur.index].despawning = true;

        std::vector<ComponentId> table_cids =
            archetypes_[entities_[cur.index].archetype_id]->signature;
        for (const ComponentId cid : table_cids) {
            const ComponentHooks hooks = components_[cid].hooks;
            if (hooks.on_despawn && is_alive(cur)) {
                const EntityRecord& r = entities_[cur.index];
                if (BlobColumn* col = archetypes_[r.archetype_id]->find_column(cid)) {
                    hooks.on_despawn(*this, cur, col->at(r.row), hooks.user_data);
                }
            }
        }

        std::vector<ComponentId> sparse_cids;
        for (const auto& [cid, ss] : sparse_sets_) {
            if (ss->contains(cur)) {
                sparse_cids.push_back(cid);
            }
        }
        for (const ComponentId cid : sparse_cids) {
            SparseSetStorage* ss = find_sparse_set(cid);
            if (!ss || !ss->contains(cur)) {
                continue;
            }
            const ComponentHooks hooks = components_[cid].hooks;
            if (hooks.on_despawn) {
                hooks.on_despawn(*this, cur, ss->get(cur), hooks.user_data);
            }
            if (SparseSetStorage* ss_after = find_sparse_set(cid)) {
                ss_after->remove(cur);
            }
        }

        // Re-fetch record and archetype right before swap-remove (hooks may have migrated cur).
        EntityRecord& rec = entities_[cur.index];
        Archetype& arch = *archetypes_[rec.archetype_id];
        const uint32_t row = rec.row;
        const uint32_t last_row = static_cast<uint32_t>(arch.entities.size() - 1U);
        if (row != last_row) {
            const Entity moved = arch.entities[last_row];
            arch.entities[row] = moved;
            entities_[moved.index].row = row;
        }
        arch.entities.pop_back();
        for (BlobColumn& col : arch.columns) {
            col.swap_remove(row);
        }

        rec.alive = false;
        rec.despawning = false;
        ++rec.generation;
        if (rec.generation == Entity::kInvalidGeneration) {
            rec.generation = 1U;
        }
        rec.next_free = free_head_;
        free_head_ = cur.index;
        --alive_count_;
    }
    return true;
}

bool World::is_alive(Entity entity) const noexcept {
    if (!entity.is_valid() || entity.index >= entities_.size()) {
        return false;
    }
    const EntityRecord& rec = entities_[entity.index];
    return rec.alive && rec.generation == entity.generation;
}

std::vector<Entity> World::all_entities() const {
    std::vector<Entity> out;
    out.reserve(alive_count_);
    for (const auto& arch : archetypes_) {
        if (arch) {
            out.insert(out.end(), arch->entities.begin(), arch->entities.end());
        }
    }
    return out;
}

ComponentId World::register_dynamic_component(ComponentMeta meta) {
    if (meta.size > 0U && !meta.is_trivially_relocatable) {
        const bool all_null = !meta.vtable.construct && !meta.vtable.destruct &&
                              !meta.vtable.copy_construct && !meta.vtable.move_construct;
        const bool all_set = meta.vtable.construct && meta.vtable.destruct &&
                             meta.vtable.copy_construct && meta.vtable.move_construct;
        if (all_null) {
            meta.is_trivially_relocatable = true;
        } else if (!all_set) {
            return kInvalidComponentId;
        }
    }
    if (!meta.name.empty()) {
        if (const auto it = name_to_cid_.find(meta.name); it != name_to_cid_.end()) {
            const ComponentMeta& ex = components_[it->second];
            if (ex.size != meta.size || ex.alignment != meta.alignment ||
                ex.policy != meta.policy ||
                ex.is_trivially_relocatable != meta.is_trivially_relocatable) {
                return kInvalidComponentId;
            }
            return it->second;
        }
    }
    const ComponentId cid = static_cast<ComponentId>(components_.size());
    meta.id = cid;
    if (meta.type_id == 0U && !meta.name.empty()) {
        meta.type_id = core::fnv1a_64(meta.name);
    }
    if (meta.policy == StoragePolicy::SparseSet) {
        sparse_sets_.emplace(cid, std::make_unique<SparseSetStorage>(meta, allocator_));
    }
    if (!meta.name.empty()) {
        name_to_cid_[meta.name] = cid;
    }
    if (meta.type_id != 0U) {
        type_id_to_cid_[meta.type_id] = cid;
    }
    components_.push_back(std::move(meta));
    return cid;
}

const ComponentMeta* World::find_component_meta(ComponentId cid) const noexcept {
    return cid < components_.size() ? &components_[cid] : nullptr;
}

ComponentId World::find_component_id_by_name(std::string_view name) const noexcept {
    if (name.empty()) {
        return kInvalidComponentId;
    }
    const auto it = name_to_cid_.find(name);
    return it != name_to_cid_.end() ? it->second : kInvalidComponentId;
}

ComponentId World::find_component_id_by_type_id(core::TypeId type_id) const noexcept {
    const auto it = type_id_to_cid_.find(type_id);
    return it != type_id_to_cid_.end() ? it->second : kInvalidComponentId;
}

uint32_t World::get_or_create_archetype(const std::vector<ComponentId>& sorted_sig) {
    const uint64_t h = hash_signature(sorted_sig);
    if (const auto it = sig_hash_to_archetypes_.find(h); it != sig_hash_to_archetypes_.end()) {
        for (const uint32_t candidate : it->second) {
            if (archetypes_[candidate] && archetypes_[candidate]->signature == sorted_sig) {
                return candidate;
            }
        }
    }
    uint32_t new_id = 0U;
    if (!free_archetype_ids_.empty()) {
        new_id = free_archetype_ids_.back();
        free_archetype_ids_.pop_back();
    } else {
        new_id = static_cast<uint32_t>(archetypes_.size());
        archetypes_.push_back(nullptr);
    }
    auto arch = std::make_unique<Archetype>();
    arch->id = new_id;
    arch->signature = sorted_sig;
    arch->columns.reserve(sorted_sig.size());
    for (uint32_t i = 0U; i < sorted_sig.size(); ++i) {
        const ComponentId cid = sorted_sig[i];
        arch->col_index.emplace(cid, i);
        arch->columns.emplace_back(components_[cid], allocator_);
    }
    archetypes_[new_id] = std::move(arch);
    sig_hash_to_archetypes_[h].push_back(new_id);
    return new_id;
}

bool World::move_entity_to_archetype(Entity entity, uint32_t dst_arch_id, ComponentId added_cid,
                                     void* added_src, bool added_move) {
    EntityRecord& rec = entities_[entity.index];
    const uint32_t src_arch_id = rec.archetype_id;
    if (src_arch_id == dst_arch_id) {
        return true;
    }
    Archetype& src = *archetypes_[src_arch_id];
    Archetype& dst = *archetypes_[dst_arch_id];
    const uint32_t src_row = rec.row;
    const uint32_t dst_row = static_cast<uint32_t>(dst.entities.size());

    // Pre-reserve dst storage before mutating any column so OOM leaves World untouched.
    dst.entities.reserve(dst.entities.size() + 1U);
    for (BlobColumn& dst_col : dst.columns) {
        if (!dst_col.reserve_additional(1U)) {
            return false;
        }
    }

    // Construct the newly added component first so a throwing copy constructor rolls back cleanly
    // before any src column has been moved from.
    BlobColumn* added_col = nullptr;
    if (added_cid != kInvalidComponentId) {
        added_col = dst.find_column(added_cid);
        if (added_col) {
            bool ok = false;
            if (added_src != nullptr) {
                ok = added_move ? added_col->push_move(added_src, tick_)
                                : added_col->push_copy(added_src, tick_);
            } else {
                ok = added_col->push_default(tick_);
            }
            if (!ok) {
                return false;
            }
        }
    }

    std::vector<BlobColumn*> pushed;
    pushed.reserve(dst.columns.size());
    if (added_col) {
        pushed.push_back(added_col);
    }
    for (BlobColumn& dst_col : dst.columns) {
        if (&dst_col == added_col) {
            continue;
        }
        bool ok = false;
        if (BlobColumn* src_col = src.find_column(dst_col.component_id())) {
            ok = dst_col.push_move(src_col->at(src_row), src_col->added_tick(src_row),
                                   src_col->changed_tick(src_row));
        } else {
            ok = dst_col.push_default(tick_);
        }
        if (!ok) {
            for (BlobColumn* p : pushed) {
                p->swap_remove(dst_row);
            }
            return false;
        }
        pushed.push_back(&dst_col);
    }

    dst.entities.push_back(entity);
    const uint32_t last_row = static_cast<uint32_t>(src.entities.size() - 1U);
    if (src_row != last_row) {
        const Entity moved = src.entities[last_row];
        src.entities[src_row] = moved;
        entities_[moved.index].row = src_row;
    }
    src.entities.pop_back();
    for (BlobColumn& src_col : src.columns) {
        src_col.swap_remove(src_row);
    }

    rec.archetype_id = dst_arch_id;
    rec.row = dst_row;
    return true;
}

void* World::add_sparse_impl(Entity entity, ComponentId cid, const ComponentMeta& meta, void* src,
                             bool move_src) {
    SparseSetStorage* ss = find_sparse_set(cid);
    if (!ss) {
        return nullptr;
    }
    const bool was_present = ss->contains(entity);
    if (was_present) {
        void* existing_ptr = ss->get(entity);
        if (src != nullptr && src == existing_ptr) {
            ss->mark_changed(entity, tick_);
            return existing_ptr;
        }
        if (meta.hooks.on_remove) {
            meta.hooks.on_remove(*this, entity, existing_ptr, meta.hooks.user_data);
            if (!is_alive(entity)) {
                return nullptr;
            }
            ss = find_sparse_set(cid);
            if (!ss) {
                return nullptr;
            }
        }
    }
    const bool ok =
        move_src ? ss->insert_move(entity, src, tick_) : ss->insert_copy(entity, src, tick_);
    if (!ok) {
        return nullptr;
    }
    if (meta.hooks.on_add) {
        meta.hooks.on_add(*this, entity, ss->get(entity), meta.hooks.user_data);
    }
    return const_cast<void*>(get_raw(entity, cid));
}

void* World::add_impl(Entity entity, ComponentId cid, void* src, bool move_src) {
    if (!is_alive(entity) || cid >= components_.size()) {
        return nullptr;
    }
    const ComponentMeta meta_copy = components_[cid];
    if (meta_copy.policy == StoragePolicy::SparseSet) {
        return add_sparse_impl(entity, cid, meta_copy, src, move_src);
    }

    uint32_t cur_arch_id = entities_[entity.index].archetype_id;
    Archetype* cur_arch = archetypes_[cur_arch_id].get();
    if (BlobColumn* existing = cur_arch->find_column(cid)) {
        const uint32_t row = entities_[entity.index].row;
        void* existing_ptr = existing->at(row);
        if (src != nullptr && src == existing_ptr) {
            existing->mark_changed(row, tick_);
            return existing_ptr;
        }
        if (meta_copy.hooks.on_remove) {
            meta_copy.hooks.on_remove(*this, entity, existing_ptr, meta_copy.hooks.user_data);
            if (!is_alive(entity)) {
                return nullptr;
            }
            cur_arch_id = entities_[entity.index].archetype_id;
            cur_arch = archetypes_[cur_arch_id].get();
            existing = cur_arch->find_column(cid);
        }
        if (existing) {
            const uint32_t cur_row = entities_[entity.index].row;
            const bool ok = move_src ? existing->overwrite_move(cur_row, src, tick_)
                                     : existing->overwrite_copy(cur_row, src, tick_);
            if (!ok) {
                return nullptr;
            }
            if (meta_copy.hooks.on_add) {
                meta_copy.hooks.on_add(*this, entity, existing->at(cur_row),
                                       meta_copy.hooks.user_data);
            }
            return const_cast<void*>(get_raw(entity, cid));
        }
    }

    uint32_t dst_id = 0U;
    if (const auto edge = cur_arch->add_edges.find(cid);
        edge != cur_arch->add_edges.end() && archetypes_[edge->second] != nullptr) {
        dst_id = edge->second;
    } else {
        std::vector<ComponentId> sig = cur_arch->signature;
        sig.insert(std::lower_bound(sig.begin(), sig.end(), cid), cid);
        dst_id = get_or_create_archetype(sig);
        archetypes_[cur_arch_id]->add_edges[cid] = dst_id;
        archetypes_[dst_id]->remove_edges[cid] = cur_arch_id;
    }
    if (!move_entity_to_archetype(entity, dst_id, cid, src, move_src)) {
        return nullptr;
    }
    if (meta_copy.hooks.on_add) {
        BlobColumn* dst_col = archetypes_[dst_id]->find_column(cid);
        void* ptr = dst_col ? dst_col->at(entities_[entity.index].row) : nullptr;
        meta_copy.hooks.on_add(*this, entity, ptr, meta_copy.hooks.user_data);
    }
    return const_cast<void*>(get_raw(entity, cid));
}

void* World::add_raw(Entity entity, ComponentId cid, const void* src) {
    return add_impl(entity, cid, const_cast<void*>(src), false);
}

void* World::add_move_raw(Entity entity, ComponentId cid, void* src) {
    return add_impl(entity, cid, src, true);
}

bool World::remove_raw(Entity entity, ComponentId cid) {
    if (!is_alive(entity) || cid >= components_.size()) {
        return false;
    }
    const ComponentMeta meta_copy = components_[cid];
    if (meta_copy.policy == StoragePolicy::SparseSet) {
        SparseSetStorage* ss = find_sparse_set(cid);
        if (!ss || !ss->contains(entity)) {
            return false;
        }
        if (meta_copy.hooks.on_remove) {
            meta_copy.hooks.on_remove(*this, entity, ss->get(entity), meta_copy.hooks.user_data);
        }
        if (!is_alive(entity)) {
            return false;
        }
        SparseSetStorage* ss_after = find_sparse_set(cid);
        return ss_after ? ss_after->remove(entity) : false;
    }

    const EntityRecord& initial_rec = entities_[entity.index];
    BlobColumn* initial_col = archetypes_[initial_rec.archetype_id]->find_column(cid);
    if (!initial_col) {
        return false;
    }
    if (meta_copy.hooks.on_remove) {
        meta_copy.hooks.on_remove(*this, entity, initial_col->at(initial_rec.row),
                                  meta_copy.hooks.user_data);
    }
    // Re-check entity & archetype after on_remove hook (hook may have migrated or despawned
    // entity).
    if (!is_alive(entity)) {
        return false;
    }
    const uint32_t cur_arch_id = entities_[entity.index].archetype_id;
    Archetype& cur_arch = *archetypes_[cur_arch_id];
    if (!cur_arch.has_component(cid)) {
        return false;
    }

    uint32_t dst_id = 0U;
    if (const auto edge = cur_arch.remove_edges.find(cid);
        edge != cur_arch.remove_edges.end() && archetypes_[edge->second] != nullptr) {
        dst_id = edge->second;
    } else {
        std::vector<ComponentId> sig = cur_arch.signature;
        sig.erase(std::remove(sig.begin(), sig.end(), cid), sig.end());
        dst_id = get_or_create_archetype(sig);
        archetypes_[cur_arch_id]->remove_edges[cid] = dst_id;
        archetypes_[dst_id]->add_edges[cid] = cur_arch_id;
    }
    return move_entity_to_archetype(entity, dst_id);
}

bool World::has_raw(Entity entity, ComponentId cid) const noexcept {
    if (!is_alive(entity) || cid >= components_.size()) {
        return false;
    }
    if (components_[cid].policy == StoragePolicy::SparseSet) {
        const auto* ss = find_sparse_set(cid);
        return ss != nullptr && ss->contains(entity);
    }
    const EntityRecord& rec = entities_[entity.index];
    return archetypes_[rec.archetype_id]->has_component(cid);
}

const void* World::get_raw(Entity entity, ComponentId cid) const noexcept {
    if (!is_alive(entity) || cid >= components_.size()) {
        return nullptr;
    }
    if (components_[cid].policy == StoragePolicy::SparseSet) {
        const auto* ss = find_sparse_set(cid);
        return ss ? ss->get(entity) : nullptr;
    }
    const EntityRecord& rec = entities_[entity.index];
    const BlobColumn* col = archetypes_[rec.archetype_id]->find_column(cid);
    return col ? col->at(rec.row) : nullptr;
}

void* World::get_mut_raw(Entity entity, ComponentId cid) noexcept {
    if (!is_alive(entity) || cid >= components_.size()) {
        return nullptr;
    }
    if (components_[cid].policy == StoragePolicy::SparseSet) {
        auto* ss = find_sparse_set(cid);
        if (!ss || !ss->contains(entity)) {
            return nullptr;
        }
        ss->mark_changed(entity, tick_);
        return ss->get(entity);
    }
    const EntityRecord& rec = entities_[entity.index];
    BlobColumn* col = archetypes_[rec.archetype_id]->find_column(cid);
    if (!col) {
        return nullptr;
    }
    col->mark_changed(rec.row, tick_);
    return col->at(rec.row);
}

Tick World::added_tick_raw(Entity entity, ComponentId cid) const noexcept {
    if (!is_alive(entity) || cid >= components_.size()) {
        return 0U;
    }
    if (components_[cid].policy == StoragePolicy::SparseSet) {
        const auto* ss = find_sparse_set(cid);
        return ss ? ss->added_tick(entity) : 0U;
    }
    const EntityRecord& rec = entities_[entity.index];
    const BlobColumn* col = archetypes_[rec.archetype_id]->find_column(cid);
    return col ? col->added_tick(rec.row) : 0U;
}

Tick World::changed_tick_raw(Entity entity, ComponentId cid) const noexcept {
    if (!is_alive(entity) || cid >= components_.size()) {
        return 0U;
    }
    if (components_[cid].policy == StoragePolicy::SparseSet) {
        const auto* ss = find_sparse_set(cid);
        return ss ? ss->changed_tick(entity) : 0U;
    }
    const EntityRecord& rec = entities_[entity.index];
    const BlobColumn* col = archetypes_[rec.archetype_id]->find_column(cid);
    return col ? col->changed_tick(rec.row) : 0U;
}

} // namespace astral::world
