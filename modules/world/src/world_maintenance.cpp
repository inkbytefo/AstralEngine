#include "astral/world/world.hpp"

#include <algorithm>

namespace astral::world {

namespace {

[[nodiscard]] uint64_t hash_sig(const std::vector<ComponentId>& sig) noexcept {
    uint64_t h = 14695981039346656037ULL;
    for (const ComponentId cid : sig) {
        h ^= static_cast<uint64_t>(cid);
        h *= 1099511628211ULL;
    }
    return h;
}

void prune_dead_edges(Archetype& arch, uint32_t dead_id) noexcept {
    for (auto it = arch.add_edges.begin(); it != arch.add_edges.end();) {
        it = (it->second == dead_id) ? arch.add_edges.erase(it) : std::next(it);
    }
    for (auto it = arch.remove_edges.begin(); it != arch.remove_edges.end();) {
        it = (it->second == dead_id) ? arch.remove_edges.erase(it) : std::next(it);
    }
}

} // namespace

void World::each_raw(ComponentId cid, const std::function<void(Entity, void*)>& fn) {
    if (cid >= components_.size() || !fn) {
        return;
    }
    if (components_[cid].policy == StoragePolicy::SparseSet) {
        SparseSetStorage* ss = find_sparse_set(cid);
        if (!ss) {
            return;
        }
        const auto& ents = ss->dense_entities();
        for (uint32_t i = 0U; i < ents.size(); ++i) {
            ss->column().mark_changed(i, tick_);
            fn(ents[i], ss->column().at(i));
        }
        return;
    }
    for (const auto& arch : archetypes_) {
        if (!arch || arch->entities.empty()) {
            continue;
        }
        BlobColumn* col = arch->find_column(cid);
        if (!col) {
            continue;
        }
        for (uint32_t row = 0U; row < arch->entities.size(); ++row) {
            col->mark_changed(row, tick_);
            fn(arch->entities[row], col->at(row));
        }
    }
}

void World::each_raw_const(ComponentId cid,
                           const std::function<void(Entity, const void*)>& fn) const {
    if (cid >= components_.size() || !fn) {
        return;
    }
    if (components_[cid].policy == StoragePolicy::SparseSet) {
        const SparseSetStorage* ss = find_sparse_set(cid);
        if (!ss) {
            return;
        }
        const auto& ents = ss->dense_entities();
        for (uint32_t i = 0U; i < ents.size(); ++i) {
            fn(ents[i], ss->column().at(i));
        }
        return;
    }
    for (const auto& arch : archetypes_) {
        if (!arch || arch->entities.empty()) {
            continue;
        }
        const BlobColumn* col = arch->find_column(cid);
        if (!col) {
            continue;
        }
        for (uint32_t row = 0U; row < arch->entities.size(); ++row) {
            fn(arch->entities[row], col->at(row));
        }
    }
}

uint32_t World::compact_empty_archetypes(uint32_t min_empty_frames) {
    std::vector<uint32_t> reclaimed_ids;
    for (uint32_t id = 1U; id < archetypes_.size(); ++id) {
        if (!archetypes_[id]) {
            continue;
        }
        if (archetypes_[id]->entities.empty() &&
            archetypes_[id]->empty_frames >= min_empty_frames) {
            const uint64_t h = hash_sig(archetypes_[id]->signature);
            if (const auto it = sig_hash_to_archetypes_.find(h);
                it != sig_hash_to_archetypes_.end()) {
                auto& vec = it->second;
                vec.erase(std::remove(vec.begin(), vec.end(), id), vec.end());
                if (vec.empty()) {
                    sig_hash_to_archetypes_.erase(it);
                }
            }
            archetypes_[id].reset();
            free_archetype_ids_.push_back(id);
            reclaimed_ids.push_back(id);
        }
    }
    if (!reclaimed_ids.empty()) {
        for (auto& arch : archetypes_) {
            if (!arch) {
                continue;
            }
            for (const uint32_t dead_id : reclaimed_ids) {
                prune_dead_edges(*arch, dead_id);
            }
        }
    }
    return static_cast<uint32_t>(reclaimed_ids.size());
}

uint32_t World::archetype_count() const noexcept {
    uint32_t count = 0U;
    for (const auto& a : archetypes_) {
        if (a) {
            ++count;
        }
    }
    return count;
}

SparseSetStorage* World::find_sparse_set(ComponentId cid) noexcept {
    const auto it = sparse_sets_.find(cid);
    return it != sparse_sets_.end() ? it->second.get() : nullptr;
}

const SparseSetStorage* World::find_sparse_set(ComponentId cid) const noexcept {
    const auto it = sparse_sets_.find(cid);
    return it != sparse_sets_.end() ? it->second.get() : nullptr;
}

} // namespace astral::world
