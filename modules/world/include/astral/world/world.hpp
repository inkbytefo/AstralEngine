#pragma once

#include "astral/core/allocator.hpp"
#include "astral/core/job_system.hpp"
#include "astral/core/reflect.hpp"
#include "astral/world/components.hpp"
#include "astral/world/entity.hpp"
#include "astral/world/events.hpp"
#include "astral/world/storage.hpp"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace astral::world {

class World;

namespace detail {

template <typename... Ts>
struct HasDuplicateTypes : std::false_type {};

template <typename T, typename... Rest>
struct HasDuplicateTypes<T, Rest...>
    : std::bool_constant<(std::is_same_v<std::remove_cvref_t<T>, std::remove_cvref_t<Rest>> ||
                          ...) ||
                         HasDuplicateTypes<Rest...>::value> {};

struct TransparentStringHash {
    using is_transparent = void;
    [[nodiscard]] size_t operator()(std::string_view sv) const noexcept {
        return std::hash<std::string_view>{}(sv);
    }
    [[nodiscard]] size_t operator()(const std::string& s) const noexcept {
        return std::hash<std::string_view>{}(s);
    }
};

} // namespace detail

template <typename... Ts>
class Query {
    static_assert(
        !detail::HasDuplicateTypes<Ts...>::value,
        "Query<Ts...> cannot contain duplicate component types (prevents mutable aliasing)");

public:
    explicit Query(World& world) noexcept : world_(world) {}

    template <typename U>
    [[nodiscard]] Query& with() {
        const ComponentId cid = find_cid_for<std::remove_cvref_t<U>>();
        if (cid == kInvalidComponentId) {
            impossible_ = true;
        } else {
            with_ids_.push_back(cid);
        }
        return *this;
    }

    template <typename U>
    [[nodiscard]] Query& without() {
        const ComponentId cid = find_cid_for<std::remove_cvref_t<U>>();
        if (cid != kInvalidComponentId) {
            without_ids_.push_back(cid);
        }
        return *this;
    }

    template <typename U>
    [[nodiscard]] Query& changed(Tick since_tick) {
        const ComponentId cid = find_cid_for<std::remove_cvref_t<U>>();
        if (cid == kInvalidComponentId) {
            impossible_ = true;
        } else {
            changed_filters_.push_back(ChangedFilter{cid, since_tick});
        }
        return *this;
    }

    template <typename Fn>
    void each(Fn&& fn);

    template <typename Fn>
    void parallel_each(core::JobSystem& jobs, uint32_t grain_size, Fn&& fn);

private:
    struct ChangedFilter {
        ComponentId cid = kInvalidComponentId;
        Tick since_tick = 0U;
    };

    template <typename U>
    [[nodiscard]] ComponentId find_cid_for() const noexcept;

    World& world_;
    std::vector<ComponentId> with_ids_;
    std::vector<ComponentId> without_ids_;
    std::vector<ChangedFilter> changed_filters_;
    bool impossible_ = false;
};

// Own high-performance Hybrid Archetype-Table + SparseSet ECS (ADR-005).
class World {
public:
    explicit World(core::IAllocator* allocator = nullptr, WorldId explicit_id = 0U);
    ~World();

    World(const World&) = delete;
    World& operator=(const World&) = delete;

    [[nodiscard]] WorldId id() const noexcept { return world_id_; }
    [[nodiscard]] Tick current_tick() const noexcept { return tick_; }
    void advance_tick() noexcept;
    void set_tick_for_testing(Tick tick) noexcept { tick_ = tick == 0U ? 1U : tick; }

    // Entity lifecycle
    [[nodiscard]] Entity spawn();
    bool despawn(Entity entity, bool reserve_slot = false);
    bool restore_reserved(Entity exact_entity);
    void release_reserved(Entity exact_entity) noexcept;
    bool spawn_at_exact(Entity exact_entity);
    [[nodiscard]] bool can_spawn_at_exact(Entity exact_entity) const noexcept;
    [[nodiscard]] bool is_slot_reserved(Entity entity) const noexcept;
    [[nodiscard]] bool is_alive(Entity entity) const noexcept;
    [[nodiscard]] bool is_valid_ref(EntityRef ref) const noexcept {
        return ref.world_id == world_id_ && is_alive(ref.entity);
    }
    [[nodiscard]] EntityRef make_ref(Entity e) const noexcept { return EntityRef{world_id_, e}; }
    [[nodiscard]] uint32_t entity_count() const noexcept { return alive_count_; }
    [[nodiscard]] std::vector<Entity> all_entities() const;

    // Component registration (typed & dynamic type-erased for Luau/Editor/Agent)
    template <typename T>
    ComponentId register_component(StoragePolicy policy = StoragePolicy::Table,
                                   ComponentHooks hooks = {}) {
        using U = std::remove_cvref_t<T>;
        const std::type_index tidx(typeid(U));
        if (const auto it = type_to_cid_.find(tidx); it != type_to_cid_.end()) {
            return it->second;
        }
        ComponentMeta meta;
        if constexpr (requires { core::TypeTraits<U>::kId; }) {
            meta.type_id = core::TypeTraits<U>::kId;
            meta.name = std::string(core::TypeTraits<U>::kName);
        } else {
            meta.name = tidx.name();
            meta.type_id = core::fnv1a_64(meta.name);
        }
        meta.size = sizeof(U);
        meta.alignment = alignof(U);
        meta.policy = policy;
        meta.is_trivially_relocatable = std::is_trivially_copyable_v<U>;
        meta.vtable = core::make_type_vtable<U>();
        meta.hooks = hooks;
        const ComponentId cid = register_dynamic_component(std::move(meta));
        assert(cid != kInvalidComponentId &&
               "Component name collision with incompatible dynamic layout");
        if (cid != kInvalidComponentId) {
            type_to_cid_.emplace(tidx, cid);
        }
        return cid;
    }

    ComponentId register_dynamic_component(ComponentMeta meta);
    [[nodiscard]] const ComponentMeta* find_component_meta(ComponentId cid) const noexcept;
    [[nodiscard]] ComponentId find_component_id_by_name(std::string_view name) const noexcept;
    [[nodiscard]] ComponentId find_component_id_by_type_id(core::TypeId type_id) const noexcept;
    [[nodiscard]] const std::vector<ComponentMeta>& registered_components() const noexcept {
        return components_;
    }

    template <typename T>
    [[nodiscard]] ComponentId component_id() {
        return register_component<std::remove_cvref_t<T>>();
    }

    template <typename T>
    [[nodiscard]] ComponentId find_component_id() const noexcept {
        using U = std::remove_cvref_t<T>;
        const auto it = type_to_cid_.find(std::type_index(typeid(U)));
        if (it != type_to_cid_.end()) {
            return it->second;
        }
        if constexpr (requires { core::TypeTraits<U>::kId; }) {
            const ComponentId cid = find_component_id_by_type_id(core::TypeTraits<U>::kId);
            const ComponentMeta* meta = find_component_meta(cid);
            if (meta && meta->size == sizeof(U) && meta->alignment == alignof(U) &&
                meta->is_trivially_relocatable == std::is_trivially_copyable_v<U> &&
                meta->name == core::TypeTraits<U>::kName) {
                return cid;
            }
            return kInvalidComponentId;
        } else {
            return kInvalidComponentId;
        }
    }

    template <typename T>
    void set_hooks(ComponentHooks hooks) {
        const ComponentId cid = component_id<T>();
        if (cid < components_.size()) {
            components_[cid].hooks = hooks;
        }
    }

    // Typed component operations
    template <typename T>
    T* add(Entity entity, T value = T{}) {
        const ComponentId cid = component_id<T>();
        void* raw = add_move_raw(entity, cid, &value);
        return static_cast<T*>(raw);
    }

    template <typename T, typename... Args>
    T* emplace(Entity entity, Args&&... args) {
        T val(std::forward<Args>(args)...);
        return add<T>(entity, std::move(val));
    }

    template <typename T>
    bool remove(Entity entity) {
        const ComponentId cid = find_component_id<T>();
        return cid != kInvalidComponentId ? remove_raw(entity, cid) : false;
    }

    template <typename T>
    [[nodiscard]] bool has(Entity entity) const noexcept {
        const ComponentId cid = find_component_id<T>();
        return cid != kInvalidComponentId && has_raw(entity, cid);
    }

    template <typename T>
    [[nodiscard]] const T* get(Entity entity) const noexcept {
        const ComponentId cid = find_component_id<T>();
        return cid != kInvalidComponentId ? static_cast<const T*>(get_raw(entity, cid)) : nullptr;
    }

    template <typename T>
    [[nodiscard]] T* get_mut(Entity entity) noexcept {
        const ComponentId cid = find_component_id<T>();
        return cid != kInvalidComponentId ? static_cast<T*>(get_mut_raw(entity, cid)) : nullptr;
    }

    // Type-erased component bridge (Luau, editor_core, agent_control)
    void* add_raw(Entity entity, ComponentId cid, const void* src);
    void* add_move_raw(Entity entity, ComponentId cid, void* src);
    bool remove_raw(Entity entity, ComponentId cid);
    [[nodiscard]] bool has_raw(Entity entity, ComponentId cid) const noexcept;
    [[nodiscard]] const void* get_raw(Entity entity, ComponentId cid) const noexcept;
    [[nodiscard]] void* get_mut_raw(Entity entity, ComponentId cid) noexcept;
    [[nodiscard]] Tick added_tick_raw(Entity entity, ComponentId cid) const noexcept;
    [[nodiscard]] Tick changed_tick_raw(Entity entity, ComponentId cid) const noexcept;
    void each_raw(ComponentId cid, const std::function<void(Entity, void*)>& fn);
    void each_raw_const(ComponentId cid, const std::function<void(Entity, const void*)>& fn) const;

    // Queries (read-only registry access — safe in parallel Schedule waves!)
    template <typename... Ts>
    [[nodiscard]] Query<Ts...> query() noexcept {
        return Query<Ts...>(*this);
    }

    // Hierarchy & depth-ordered transform propagation
    bool set_parent(Entity child, Entity parent);
    bool set_parent_at(Entity child, Entity parent, size_t sibling_index);
    bool clear_parent(Entity child);
    void propagate_transforms();

    // Maintenance & events
    uint32_t compact_empty_archetypes(uint32_t min_empty_frames = 0U);
    [[nodiscard]] uint32_t archetype_count() const noexcept;
    [[nodiscard]] EventRegistry& events() noexcept { return events_; }
    [[nodiscard]] const EventRegistry& events() const noexcept { return events_; }
    [[nodiscard]] core::IAllocator& allocator() noexcept { return *allocator_; }

    [[nodiscard]] const std::vector<std::unique_ptr<Archetype>>& archetypes() const noexcept {
        return archetypes_;
    }
    [[nodiscard]] SparseSetStorage* find_sparse_set(ComponentId cid) noexcept;
    [[nodiscard]] const SparseSetStorage* find_sparse_set(ComponentId cid) const noexcept;

private:
    struct EntityRecord {
        uint32_t generation = 1U;
        uint32_t archetype_id = 0U;
        uint32_t row = 0U;
        uint32_t next_free = Entity::kInvalidIndex;
        uint32_t reserved_generation = Entity::kInvalidGeneration;
        bool alive = false;
        bool despawning = false;
        bool reserved = false;
        bool reserve_pending = false;
        bool ever_spawned = false;
    };

    void ensure_default_components();
    void retire_despawning_entity(Entity cur, bool reserve_slot);
    bool unlink_from_freelist(uint32_t target_idx) noexcept;
    uint32_t get_or_create_archetype(const std::vector<ComponentId>& sorted_sig);
    bool move_entity_to_archetype(Entity entity, uint32_t dst_arch_id,
                                  ComponentId added_cid = kInvalidComponentId,
                                  void* added_src = nullptr, bool added_move = false);
    void* add_sparse_impl(Entity entity, ComponentId cid, const ComponentMeta& meta, void* src,
                          bool move_src);
    void* add_impl(Entity entity, ComponentId cid, void* src, bool move_src);
    void detach_from_current_parent(Entity child);
    void update_subtree_depths(Entity root, uint16_t depth);
    [[nodiscard]] bool is_ancestor_of(Entity maybe_ancestor, Entity node) const noexcept;
    void collect_subtree(Entity root, std::vector<Entity>& out) const;
    void check_change_ticks() noexcept;
    static void on_child_of_added(World& w, Entity child, void* comp, void*);
    static void on_child_of_removed(World& w, Entity child, void* comp, void*);

    WorldId world_id_ = 1U;
    std::unique_ptr<core::SystemAllocator> owned_allocator_;
    core::IAllocator* allocator_ = nullptr;
    Tick tick_ = 1U;
    uint32_t alive_count_ = 0U;
    uint32_t free_head_ = Entity::kInvalidIndex;
    bool in_hierarchy_op_ = false;

    std::vector<EntityRecord> entities_;
    std::vector<ComponentMeta> components_;
    std::unordered_map<std::type_index, ComponentId> type_to_cid_;
    std::unordered_map<std::string, ComponentId, detail::TransparentStringHash, std::equal_to<>>
        name_to_cid_;
    std::unordered_map<core::TypeId, ComponentId> type_id_to_cid_;

    std::vector<std::unique_ptr<Archetype>> archetypes_;
    std::vector<uint32_t> free_archetype_ids_;
    std::unordered_map<uint64_t, std::vector<uint32_t>> sig_hash_to_archetypes_;
    std::unordered_map<ComponentId, std::unique_ptr<SparseSetStorage>> sparse_sets_;
    EventRegistry events_;
};

// --- Query<Ts...> template implementation ---

template <typename... Ts>
template <typename U>
ComponentId Query<Ts...>::find_cid_for() const noexcept {
    return world_.find_component_id<U>();
}

namespace detail {

template <typename T>
[[nodiscard]] inline T* fetch_component_ptr(World& world, Archetype& arch, uint32_t row,
                                            Entity entity, ComponentId cid,
                                            Tick write_tick) noexcept {
    using U = std::remove_cvref_t<T>;
    constexpr bool kIsMut = !std::is_const_v<T>;
    if (BlobColumn* col = arch.find_column(cid)) {
        if constexpr (kIsMut) {
            col->mark_changed(row, write_tick);
        }
        return static_cast<U*>(col->at(row));
    }
    if (SparseSetStorage* ss = world.find_sparse_set(cid)) {
        if constexpr (kIsMut) {
            ss->mark_changed(entity, write_tick);
        }
        return static_cast<U*>(ss->get(entity));
    }
    return nullptr;
}

inline bool archetype_passes_table_filters(const World& world, const Archetype& arch,
                                           const std::vector<ComponentId>& required,
                                           const std::vector<ComponentId>& without_ids) noexcept {
    for (const ComponentId cid : required) {
        const auto* meta = world.find_component_meta(cid);
        if (meta && meta->policy == StoragePolicy::Table && !arch.has_component(cid)) {
            return false;
        }
    }
    for (const ComponentId cid : without_ids) {
        const auto* meta = world.find_component_meta(cid);
        if (meta && meta->policy == StoragePolicy::Table && arch.has_component(cid)) {
            return false;
        }
    }
    return true;
}

inline bool entity_matches_filters(const World& world, const Archetype& arch, Entity entity,
                                   const std::vector<ComponentId>& req_ids,
                                   const std::vector<ComponentId>& without_ids) noexcept {
    for (const ComponentId cid : req_ids) {
        if (!arch.has_component(cid) && !world.has_raw(entity, cid)) {
            return false;
        }
    }
    for (const ComponentId cid : without_ids) {
        if (arch.has_component(cid) || world.has_raw(entity, cid)) {
            return false;
        }
    }
    return true;
}

} // namespace detail

template <typename... Ts>
template <typename Fn>
void Query<Ts...>::each(Fn&& fn) {
    if (impossible_) {
        return;
    }
    const std::array<ComponentId, sizeof...(Ts)> cids = {
        world_.find_component_id<std::remove_cvref_t<Ts>>()...};
    for (const ComponentId cid : cids) {
        if (cid == kInvalidComponentId) {
            return;
        }
    }
    std::vector<ComponentId> required(cids.begin(), cids.end());
    required.insert(required.end(), with_ids_.begin(), with_ids_.end());

    const Tick tick = world_.current_tick();
    for (const auto& arch_ptr : world_.archetypes()) {
        if (!arch_ptr || arch_ptr->entities.empty() ||
            !detail::archetype_passes_table_filters(world_, *arch_ptr, required, without_ids_)) {
            continue;
        }
        Archetype& arch = *arch_ptr;
        const uint32_t count = static_cast<uint32_t>(arch.entities.size());
        for (uint32_t row = 0U; row < count; ++row) {
            const Entity e = arch.entities[row];
            if (!detail::entity_matches_filters(world_, arch, e, required, without_ids_)) {
                continue;
            }
            bool changed_ok = true;
            for (const ChangedFilter& cf : changed_filters_) {
                if (!is_tick_newer(world_.changed_tick_raw(e, cf.cid), cf.since_tick, tick)) {
                    changed_ok = false;
                    break;
                }
            }
            if (!changed_ok) {
                continue;
            }
            auto invoke = [&]<size_t... Is>(std::index_sequence<Is...>) {
                fn(e, *detail::fetch_component_ptr<Ts>(world_, arch, row, e, cids[Is], tick)...);
            };
            invoke(std::make_index_sequence<sizeof...(Ts)>{});
        }
    }
}

template <typename... Ts>
template <typename Fn>
void Query<Ts...>::parallel_each(core::JobSystem& jobs, uint32_t grain_size, Fn&& fn) {
    if (impossible_) {
        return;
    }
    const std::array<ComponentId, sizeof...(Ts)> cids = {
        world_.find_component_id<std::remove_cvref_t<Ts>>()...};
    for (const ComponentId cid : cids) {
        if (cid == kInvalidComponentId) {
            return;
        }
    }
    std::vector<ComponentId> required(cids.begin(), cids.end());
    required.insert(required.end(), with_ids_.begin(), with_ids_.end());

    const Tick tick = world_.current_tick();
    for (const auto& arch_ptr : world_.archetypes()) {
        if (!arch_ptr || arch_ptr->entities.empty() ||
            !detail::archetype_passes_table_filters(world_, *arch_ptr, required, without_ids_)) {
            continue;
        }
        Archetype& arch = *arch_ptr;
        const uint32_t count = static_cast<uint32_t>(arch.entities.size());
        jobs.parallel_for(count, grain_size, [&](uint32_t begin, uint32_t end, uint32_t) {
            for (uint32_t row = begin; row < end; ++row) {
                const Entity e = arch.entities[row];
                if (!detail::entity_matches_filters(world_, arch, e, required, without_ids_)) {
                    continue;
                }
                bool changed_ok = true;
                for (const ChangedFilter& cf : changed_filters_) {
                    if (!is_tick_newer(world_.changed_tick_raw(e, cf.cid), cf.since_tick, tick)) {
                        changed_ok = false;
                        break;
                    }
                }
                if (!changed_ok) {
                    continue;
                }
                auto invoke = [&]<size_t... Is>(std::index_sequence<Is...>) {
                    fn(e,
                       *detail::fetch_component_ptr<Ts>(world_, arch, row, e, cids[Is], tick)...);
                };
                invoke(std::make_index_sequence<sizeof...(Ts)>{});
            }
        });
    }
}

} // namespace astral::world
