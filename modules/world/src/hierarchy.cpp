#include "astral/world/components.hpp"
#include "astral/world/world.hpp"

#include <algorithm>
#include <limits>
#include <unordered_set>
#include <vector>

namespace astral::world {

namespace {

struct BoolGuard {
    bool& flag;
    bool prev;
    explicit BoolGuard(bool& f) noexcept : flag(f), prev(f) { flag = true; }
    ~BoolGuard() { flag = prev; }
};

} // namespace

void register_core_components(core::TypeRegistry& registry) {
    registry.register_reflected<Name>();
    registry.register_reflected<LocalTransform>();
}

void World::on_child_of_added(World& w, Entity child, void* comp, void*) {
    if (w.in_hierarchy_op_ || !comp) {
        return;
    }
    const Entity parent = static_cast<const ChildOf*>(comp)->parent;
    const BoolGuard guard(w.in_hierarchy_op_);
    if (!w.is_alive(parent) || w.entities_[parent.index].despawning ||
        w.entities_[child.index].despawning || parent == child || w.is_ancestor_of(child, parent)) {
        w.remove<ChildOf>(child);
        w.remove<HierarchyDepth>(child);
        return;
    }
    auto* children = w.get_mut<Children>(parent);
    if (!children) {
        children = w.add<Children>(parent, Children{});
    }
    if (!children) {
        w.remove<ChildOf>(child);
        w.remove<HierarchyDepth>(child);
        return;
    }
    if (std::find(children->list.begin(), children->list.end(), child) == children->list.end()) {
        children->list.push_back(child);
    }
    const uint16_t parent_depth =
        w.get<HierarchyDepth>(parent) ? w.get<HierarchyDepth>(parent)->depth : 0U;
    w.update_subtree_depths(child, static_cast<uint16_t>(parent_depth + 1U));
}

void World::on_child_of_removed(World& w, Entity child, void* comp, void*) {
    if (w.in_hierarchy_op_ || !comp) {
        return;
    }
    const Entity old_parent = static_cast<const ChildOf*>(comp)->parent;
    const BoolGuard guard(w.in_hierarchy_op_);
    if (auto* children = w.get_mut<Children>(old_parent)) {
        auto& list = children->list;
        list.erase(std::remove(list.begin(), list.end(), child), list.end());
    }
    w.update_subtree_depths(child, 0U);
}

bool World::is_ancestor_of(Entity maybe_ancestor, Entity node) const noexcept {
    Entity cur = node;
    const size_t max_hops = entities_.size() + 1U;
    for (size_t hops = 0U; hops < max_hops; ++hops) {
        const auto* parent_link = get<ChildOf>(cur);
        if (!parent_link) {
            return false;
        }
        if (parent_link->parent == maybe_ancestor) {
            return true;
        }
        cur = parent_link->parent;
    }
    return false;
}

void World::detach_from_current_parent(Entity child) {
    const auto* existing = get<ChildOf>(child);
    if (!existing) {
        return;
    }
    const Entity old_parent = existing->parent;
    const BoolGuard guard(in_hierarchy_op_);
    if (auto* children = get_mut<Children>(old_parent)) {
        auto& list = children->list;
        list.erase(std::remove(list.begin(), list.end(), child), list.end());
    }
    remove<ChildOf>(child);
    remove<HierarchyDepth>(child);
}

void World::update_subtree_depths(Entity root, uint16_t depth) {
    std::unordered_set<uint64_t> visited;
    std::vector<std::pair<Entity, uint16_t>> stack;
    stack.emplace_back(root, depth);
    while (!stack.empty()) {
        const auto [node, d] = stack.back();
        stack.pop_back();
        if (!visited.insert(node.pack()).second) {
            continue;
        }
        if (d > 0U) {
            add<HierarchyDepth>(node, HierarchyDepth{d});
        } else {
            remove<HierarchyDepth>(node);
        }
        if (const auto* children = get<Children>(node)) {
            for (const Entity ch : children->list) {
                if (is_alive(ch)) {
                    stack.emplace_back(ch, static_cast<uint16_t>(d + 1U));
                }
            }
        }
    }
}

void World::collect_subtree(Entity root, std::vector<Entity>& out) const {
    std::unordered_set<uint64_t> visited;
    std::vector<Entity> stack{root};
    while (!stack.empty()) {
        const Entity cur = stack.back();
        stack.pop_back();
        if (!visited.insert(cur.pack()).second) {
            continue;
        }
        out.push_back(cur);
        if (const auto* children = get<Children>(cur)) {
            for (const Entity ch : children->list) {
                if (is_alive(ch)) {
                    stack.push_back(ch);
                }
            }
        }
    }
}

bool World::set_parent(Entity child, Entity parent) {
    return set_parent_at(child, parent, std::numeric_limits<size_t>::max());
}

bool World::set_parent_at(Entity child, Entity parent, size_t sibling_index) {
    if (!is_alive(child) || !is_alive(parent) || entities_[child.index].despawning ||
        entities_[parent.index].despawning || child == parent) {
        return false;
    }
    if (is_ancestor_of(child, parent)) {
        return false;
    }
    const BoolGuard guard(in_hierarchy_op_);
    const auto* old_co = get<ChildOf>(child);
    const Entity old_parent = old_co ? old_co->parent : Entity{};

    auto* children = get_mut<Children>(parent);
    if (!children) {
        children = add<Children>(parent, Children{});
    }
    if (!children) {
        return false;
    }
    if (old_parent != parent) {
        children->list.reserve(children->list.size() + 1U);
        if (!old_co) {
            if (!add<ChildOf>(child, ChildOf{parent})) {
                return false;
            }
        } else {
            get_mut<ChildOf>(child)->parent = parent;
        }
        if (old_parent.is_valid()) {
            if (auto* old_children = get_mut<Children>(old_parent)) {
                auto& ol = old_children->list;
                ol.erase(std::remove(ol.begin(), ol.end(), child), ol.end());
            }
        }
        children = get_mut<Children>(parent);
    } else {
        auto& nl = children->list;
        nl.erase(std::remove(nl.begin(), nl.end(), child), nl.end());
    }
    const size_t clamped = std::min(sibling_index, children->list.size());
    children->list.insert(children->list.begin() + static_cast<ptrdiff_t>(clamped), child);

    uint16_t parent_depth = 0U;
    if (const auto* pd = get<HierarchyDepth>(parent)) {
        parent_depth = pd->depth;
    }
    update_subtree_depths(child, static_cast<uint16_t>(parent_depth + 1U));
    return true;
}

bool World::clear_parent(Entity child) {
    if (!is_alive(child) || entities_[child.index].despawning || !has<ChildOf>(child)) {
        return false;
    }
    const BoolGuard guard(in_hierarchy_op_);
    detach_from_current_parent(child);
    update_subtree_depths(child, 0U);
    return true;
}

void World::propagate_transforms() {
    // 1. Fast branchless root pass for unparented entities (zero hierarchy overhead).
    query<const LocalTransform, WorldTransform>().without<ChildOf>().each(
        [](Entity, const LocalTransform& local, WorldTransform& world) {
            world.matrix = local.value.to_matrix();
        });

    // 2. Bucket parented entities by depth (read-only WorldTransform query avoids double-dirty).
    std::vector<std::vector<Entity>> buckets;
    query<const LocalTransform, const WorldTransform, const ChildOf, const HierarchyDepth>().each(
        [&](Entity e, const LocalTransform&, const WorldTransform&, const ChildOf&,
            const HierarchyDepth& hd) {
            if (hd.depth == 0U) {
                return;
            }
            if (hd.depth >= buckets.size()) {
                buckets.resize(static_cast<size_t>(hd.depth) + 1U);
            }
            buckets[hd.depth].push_back(e);
        });

    const size_t max_hops = entities_.size() + 1U;
    for (size_t d = 1U; d < buckets.size(); ++d) {
        for (const Entity e : buckets[d]) {
            const auto* link = get<ChildOf>(e);
            const auto* local = get<LocalTransform>(e);
            auto* world_xform = get_mut<WorldTransform>(e);
            if (!link || !local || !world_xform) {
                continue;
            }
            // Walk ancestors up to the nearest WorldTransform, accumulating any intermediate
            // LocalTransforms on transform-less group/folder nodes.
            math::Mat4 accumulated = local->value.to_matrix();
            Entity anc = link->parent;
            for (size_t hops = 0U; hops < max_hops && is_alive(anc); ++hops) {
                if (const auto* anc_world = get<WorldTransform>(anc)) {
                    accumulated = anc_world->matrix * accumulated;
                    break;
                }
                if (const auto* anc_local = get<LocalTransform>(anc)) {
                    accumulated = anc_local->value.to_matrix() * accumulated;
                }
                const auto* up = get<ChildOf>(anc);
                if (!up) {
                    break;
                }
                anc = up->parent;
            }
            world_xform->matrix = accumulated;
        }
    }
}

} // namespace astral::world
