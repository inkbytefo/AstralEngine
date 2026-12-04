#include "astral/world/world.hpp"

namespace astral::world {

bool World::unlink_from_freelist(uint32_t target_idx) noexcept {
    uint32_t prev = Entity::kInvalidIndex;
    uint32_t cur = free_head_;
    while (cur != Entity::kInvalidIndex) {
        if (cur == target_idx) {
            const uint32_t next = entities_[cur].next_free;
            if (prev == Entity::kInvalidIndex) {
                free_head_ = next;
            } else {
                entities_[prev].next_free = next;
            }
            entities_[cur].next_free = Entity::kInvalidIndex;
            return true;
        }
        prev = cur;
        cur = entities_[cur].next_free;
    }
    return false;
}

bool World::is_slot_reserved(Entity entity) const noexcept {
    if (!entity.is_valid() || entity.index >= entities_.size()) {
        return false;
    }
    const EntityRecord& rec = entities_[entity.index];
    return !rec.alive && rec.reserved && rec.reserved_generation == entity.generation;
}

bool World::restore_reserved(Entity exact_entity) {
    if (!exact_entity.is_valid() || exact_entity.index >= entities_.size()) {
        return false;
    }
    EntityRecord& rec = entities_[exact_entity.index];
    if (rec.alive || !rec.reserved || rec.reserved_generation != exact_entity.generation) {
        return false;
    }
    rec.generation = exact_entity.generation;
    rec.reserved = false;
    rec.reserve_pending = false;
    rec.reserved_generation = Entity::kInvalidGeneration;
    rec.despawning = false;
    rec.next_free = Entity::kInvalidIndex;
    rec.alive = true;
    rec.ever_spawned = true;
    Archetype& root_arch = *archetypes_[0];
    rec.archetype_id = 0U;
    rec.row = static_cast<uint32_t>(root_arch.entities.size());
    root_arch.entities.push_back(exact_entity);
    ++alive_count_;
    return true;
}

void World::release_reserved(Entity exact_entity) noexcept {
    if (!exact_entity.is_valid() || exact_entity.index >= entities_.size()) {
        return;
    }
    EntityRecord& rec = entities_[exact_entity.index];
    if (!rec.alive && rec.reserved && rec.reserved_generation == exact_entity.generation) {
        rec.reserved = false;
        rec.reserve_pending = false;
        rec.reserved_generation = Entity::kInvalidGeneration;
        rec.next_free = free_head_;
        free_head_ = exact_entity.index;
    }
}

bool World::can_spawn_at_exact(Entity exact_entity) const noexcept {
    constexpr uint32_t kMaxExactEntityIndex = 10000000U;
    if (!exact_entity.is_valid() || exact_entity.index >= kMaxExactEntityIndex) {
        return false;
    }
    if (exact_entity.index < entities_.size()) {
        const EntityRecord& rec = entities_[exact_entity.index];
        return !rec.alive && !rec.reserved && !rec.ever_spawned;
    }
    return true;
}

bool World::spawn_at_exact(Entity exact_entity) {
    if (!can_spawn_at_exact(exact_entity)) {
        return false;
    }
    if (exact_entity.index < entities_.size()) {
        if (!unlink_from_freelist(exact_entity.index)) {
            return false;
        }
    } else {
        while (entities_.size() < exact_entity.index) {
            const uint32_t free_idx = static_cast<uint32_t>(entities_.size());
            EntityRecord blank{};
            blank.next_free = free_head_;
            free_head_ = free_idx;
            entities_.push_back(blank);
        }
        entities_.push_back(EntityRecord{});
    }

    EntityRecord& rec = entities_[exact_entity.index];
    rec.generation = exact_entity.generation;
    rec.reserved = false;
    rec.reserve_pending = false;
    rec.reserved_generation = Entity::kInvalidGeneration;
    rec.despawning = false;
    rec.next_free = Entity::kInvalidIndex;
    rec.alive = true;
    rec.ever_spawned = true;
    Archetype& root_arch = *archetypes_[0];
    rec.archetype_id = 0U;
    rec.row = static_cast<uint32_t>(root_arch.entities.size());
    root_arch.entities.push_back(exact_entity);
    ++alive_count_;
    return true;
}

void World::retire_despawning_entity(Entity cur, bool reserve_slot) {
    entities_[cur.index].despawning = true;

    std::vector<ComponentId> table_cids = archetypes_[entities_[cur.index].archetype_id]->signature;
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
    }
    for (auto& [cid, ss] : sparse_sets_) {
        (void)cid;
        ss->remove(cur);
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

    const uint32_t dead_gen = rec.generation;
    const bool do_reserve = reserve_slot || rec.reserve_pending;
    rec.alive = false;
    rec.despawning = false;
    rec.reserve_pending = false;
    ++rec.generation;
    if (rec.generation == Entity::kInvalidGeneration) {
        rec.generation = 1U;
    }
    if (do_reserve) {
        rec.reserved = true;
        rec.reserved_generation = dead_gen;
        rec.next_free = Entity::kInvalidIndex;
    } else {
        rec.reserved = false;
        rec.reserved_generation = Entity::kInvalidGeneration;
        rec.next_free = free_head_;
        free_head_ = cur.index;
    }
    --alive_count_;
}

bool World::despawn(Entity entity, bool reserve_slot) {
    if (!is_alive(entity) || entities_[entity.index].despawning) {
        return false;
    }
    std::vector<Entity> to_destroy;
    collect_subtree(entity, to_destroy);
    detach_from_current_parent(entity);
    for (const Entity e : to_destroy) {
        if (e.index < entities_.size()) {
            entities_[e.index].despawning = true;
            if (reserve_slot) {
                entities_[e.index].reserve_pending = true;
            }
        }
    }

    // Destroy children before parents; snapshot component IDs and re-resolve live slots across
    // hooks so re-entrant spawn/add/remove/despawn never causes UAF or freelist cycles.
    for (auto it = to_destroy.rbegin(); it != to_destroy.rend(); ++it) {
        const Entity cur = *it;
        if (is_alive(cur)) {
            retire_despawning_entity(cur, reserve_slot);
        }
    }
    return true;
}

} // namespace astral::world
