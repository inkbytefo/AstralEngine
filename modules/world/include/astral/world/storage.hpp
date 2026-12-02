#pragma once

#include "astral/core/allocator.hpp"
#include "astral/world/entity.hpp"

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace astral::world {

// Contiguous aligned type-erased SoA column with per-row added/changed Tick tracking.
class BlobColumn {
public:
    BlobColumn() = default;
    BlobColumn(const ComponentMeta& meta, core::IAllocator* allocator) noexcept;
    ~BlobColumn();

    BlobColumn(const BlobColumn&) = delete;
    BlobColumn& operator=(const BlobColumn&) = delete;
    BlobColumn(BlobColumn&& other) noexcept;
    BlobColumn& operator=(BlobColumn&& other) noexcept;

    bool reserve_additional(uint32_t extra);
    bool push_copy(const void* src, Tick tick);
    bool push_move(void* src, Tick tick);
    bool push_move(void* src, Tick added_tick, Tick changed_tick);
    bool push_default(Tick tick);
    bool overwrite_copy(uint32_t row, const void* src, Tick tick);
    bool overwrite_move(uint32_t row, void* src, Tick tick);
    void swap_remove(uint32_t row) noexcept;
    void clear() noexcept;
    void clamp_ticks(Tick current_tick) noexcept;

    [[nodiscard]] void* at(uint32_t row) noexcept;
    [[nodiscard]] const void* at(uint32_t row) const noexcept;
    [[nodiscard]] Tick added_tick(uint32_t row) const noexcept { return added_ticks_[row]; }
    [[nodiscard]] Tick changed_tick(uint32_t row) const noexcept { return changed_ticks_[row]; }
    void mark_changed(uint32_t row, Tick tick) noexcept { changed_ticks_[row] = tick; }

    [[nodiscard]] uint32_t size() const noexcept { return count_; }
    [[nodiscard]] ComponentId component_id() const noexcept { return cid_; }

private:
    bool reserve(uint32_t new_cap);

    core::IAllocator* allocator_ = nullptr;
    ComponentId cid_ = kInvalidComponentId;
    size_t elem_size_ = 0U;
    size_t elem_align_ = 1U;
    size_t stride_ = 0U;
    bool trivially_relocatable_ = false;
    core::TypeVTable vtable_{};
    uint8_t* data_ = nullptr;
    uint32_t count_ = 0U;
    uint32_t capacity_ = 0U;
    std::vector<Tick> added_ticks_;
    std::vector<Tick> changed_ticks_;
};

// O(1) sparse-set pool for high-churn components (avoids archetype table migration).
class SparseSetStorage {
public:
    SparseSetStorage(const ComponentMeta& meta, core::IAllocator* allocator) noexcept;

    bool insert_copy(Entity entity, const void* src, Tick tick);
    bool insert_move(Entity entity, void* src, Tick tick);
    bool remove(Entity entity) noexcept;
    [[nodiscard]] bool contains(Entity entity) const noexcept;
    [[nodiscard]] void* get(Entity entity) noexcept;
    [[nodiscard]] const void* get(Entity entity) const noexcept;
    [[nodiscard]] Tick added_tick(Entity entity) const noexcept;
    [[nodiscard]] Tick changed_tick(Entity entity) const noexcept;
    void mark_changed(Entity entity, Tick tick) noexcept;
    void clamp_ticks(Tick current_tick) noexcept { column_.clamp_ticks(current_tick); }

    [[nodiscard]] uint32_t size() const noexcept { return column_.size(); }
    [[nodiscard]] const std::vector<Entity>& dense_entities() const noexcept { return dense_; }
    [[nodiscard]] BlobColumn& column() noexcept { return column_; }
    [[nodiscard]] const BlobColumn& column() const noexcept { return column_; }

private:
    static constexpr uint32_t kInvalidDense = 0xFFFFFFFFU;

    BlobColumn column_;
    std::vector<Entity> dense_;
    std::vector<uint32_t> sparse_;
};

struct Archetype {
    uint32_t id = 0U;
    std::vector<ComponentId> signature;
    std::vector<Entity> entities;
    std::vector<BlobColumn> columns;
    std::unordered_map<ComponentId, uint32_t> col_index;
    std::unordered_map<ComponentId, uint32_t> add_edges;
    std::unordered_map<ComponentId, uint32_t> remove_edges;
    uint32_t empty_frames = 0U;

    [[nodiscard]] bool has_component(ComponentId cid) const noexcept {
        return col_index.find(cid) != col_index.end();
    }
    [[nodiscard]] BlobColumn* find_column(ComponentId cid) noexcept {
        const auto it = col_index.find(cid);
        return it != col_index.end() ? &columns[it->second] : nullptr;
    }
    [[nodiscard]] const BlobColumn* find_column(ComponentId cid) const noexcept {
        const auto it = col_index.find(cid);
        return it != col_index.end() ? &columns[it->second] : nullptr;
    }
};

} // namespace astral::world
