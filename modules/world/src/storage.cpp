#include "astral/world/storage.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <utility>

namespace astral::world {

namespace {

[[nodiscard]] size_t round_up_stride(size_t size, size_t align) noexcept {
    if (size == 0U) {
        return 0U;
    }
    const size_t a = std::max<size_t>(align, 1U);
    return ((size + a - 1U) / a) * a;
}

} // namespace

BlobColumn::BlobColumn(const ComponentMeta& meta, core::IAllocator* allocator) noexcept
    : allocator_(allocator), cid_(meta.id), elem_size_(meta.size),
      elem_align_(std::max<size_t>(meta.alignment, 1U)),
      stride_(round_up_stride(meta.size, meta.alignment)),
      trivially_relocatable_(meta.is_trivially_relocatable), vtable_(meta.vtable) {}

BlobColumn::~BlobColumn() {
    clear();
    if (data_ && allocator_) {
        allocator_->deallocate(data_, stride_ * capacity_, std::max<size_t>(elem_align_, 16U));
    }
}

BlobColumn::BlobColumn(BlobColumn&& other) noexcept
    : allocator_(other.allocator_), cid_(other.cid_), elem_size_(other.elem_size_),
      elem_align_(other.elem_align_), stride_(other.stride_),
      trivially_relocatable_(other.trivially_relocatable_), vtable_(other.vtable_),
      data_(std::exchange(other.data_, nullptr)), count_(std::exchange(other.count_, 0U)),
      capacity_(std::exchange(other.capacity_, 0U)), added_ticks_(std::move(other.added_ticks_)),
      changed_ticks_(std::move(other.changed_ticks_)) {}

BlobColumn& BlobColumn::operator=(BlobColumn&& other) noexcept {
    if (this == &other) {
        return *this;
    }
    clear();
    if (data_ && allocator_) {
        allocator_->deallocate(data_, stride_ * capacity_, std::max<size_t>(elem_align_, 16U));
    }
    allocator_ = other.allocator_;
    cid_ = other.cid_;
    elem_size_ = other.elem_size_;
    elem_align_ = other.elem_align_;
    stride_ = other.stride_;
    trivially_relocatable_ = other.trivially_relocatable_;
    vtable_ = other.vtable_;
    data_ = std::exchange(other.data_, nullptr);
    count_ = std::exchange(other.count_, 0U);
    capacity_ = std::exchange(other.capacity_, 0U);
    added_ticks_ = std::move(other.added_ticks_);
    changed_ticks_ = std::move(other.changed_ticks_);
    return *this;
}

bool BlobColumn::reserve(uint32_t new_cap) {
    if (stride_ == 0U || new_cap <= capacity_) {
        return true;
    }
    if (!allocator_ || new_cap > std::numeric_limits<size_t>::max() / stride_) {
        return false;
    }
    const size_t alloc_align = std::max<size_t>(elem_align_, 16U);
    auto* new_data = static_cast<uint8_t*>(allocator_->allocate(stride_ * new_cap, alloc_align));
    if (!new_data) {
        return false;
    }
    if (count_ > 0U && data_) {
        if (trivially_relocatable_) {
            std::memcpy(new_data, data_, stride_ * count_);
        } else if (vtable_.move_construct && vtable_.destruct) {
            for (uint32_t i = 0U; i < count_; ++i) {
                uint8_t* dst = new_data + static_cast<size_t>(i) * stride_;
                uint8_t* src = data_ + static_cast<size_t>(i) * stride_;
                vtable_.move_construct(dst, src);
                vtable_.destruct(src);
            }
        }
    }
    if (data_) {
        allocator_->deallocate(data_, stride_ * capacity_, alloc_align);
    }
    data_ = new_data;
    capacity_ = new_cap;
    return true;
}

bool BlobColumn::reserve_additional(uint32_t extra) {
    if (extra > std::numeric_limits<uint32_t>::max() - count_) {
        return false;
    }
    const uint32_t needed = count_ + extra;
    if (stride_ > 0U && needed > capacity_) {
        uint32_t next_cap = capacity_ == 0U ? 16U : capacity_;
        while (next_cap < needed) {
            if (next_cap > std::numeric_limits<uint32_t>::max() / 2U) {
                next_cap = needed;
                break;
            }
            next_cap *= 2U;
        }
        if (!reserve(next_cap)) {
            return false;
        }
    }
    added_ticks_.reserve(needed);
    changed_ticks_.reserve(needed);
    return true;
}

bool BlobColumn::push_copy(const void* src, Tick tick) {
    if (stride_ > 0U && count_ == capacity_) {
        if (capacity_ > std::numeric_limits<uint32_t>::max() / 2U) {
            return false;
        }
        if (!reserve(capacity_ == 0U ? 16U : capacity_ * 2U)) {
            return false;
        }
    }
    added_ticks_.reserve(static_cast<size_t>(count_) + 1U);
    changed_ticks_.reserve(static_cast<size_t>(count_) + 1U);
    if (stride_ > 0U) {
        if (!data_) {
            return false;
        }
        uint8_t* dst = data_ + static_cast<size_t>(count_) * stride_;
        if (src) {
            if (trivially_relocatable_) {
                std::memcpy(dst, src, elem_size_);
            } else if (vtable_.copy_construct) {
                vtable_.copy_construct(dst, src);
            } else {
                return false;
            }
        } else if (vtable_.construct) {
            vtable_.construct(dst);
        } else {
            std::memset(dst, 0, elem_size_);
        }
    }
    added_ticks_.push_back(tick);
    changed_ticks_.push_back(tick);
    ++count_;
    return true;
}

bool BlobColumn::push_move(void* src, Tick tick) {
    return push_move(src, tick, tick);
}

bool BlobColumn::push_move(void* src, Tick added_tick, Tick changed_tick) {
    if (stride_ > 0U && count_ == capacity_) {
        if (capacity_ > std::numeric_limits<uint32_t>::max() / 2U) {
            return false;
        }
        if (!reserve(capacity_ == 0U ? 16U : capacity_ * 2U)) {
            return false;
        }
    }
    added_ticks_.reserve(static_cast<size_t>(count_) + 1U);
    changed_ticks_.reserve(static_cast<size_t>(count_) + 1U);
    if (stride_ > 0U) {
        if (!data_) {
            return false;
        }
        uint8_t* dst = data_ + static_cast<size_t>(count_) * stride_;
        if (src) {
            if (trivially_relocatable_) {
                std::memcpy(dst, src, elem_size_);
            } else if (vtable_.move_construct) {
                vtable_.move_construct(dst, src);
            } else {
                return false;
            }
        } else if (vtable_.construct) {
            vtable_.construct(dst);
        } else {
            std::memset(dst, 0, elem_size_);
        }
    }
    added_ticks_.push_back(added_tick);
    changed_ticks_.push_back(changed_tick);
    ++count_;
    return true;
}

bool BlobColumn::push_default(Tick tick) {
    return push_copy(nullptr, tick);
}

bool BlobColumn::overwrite_copy(uint32_t row, const void* src, Tick tick) {
    if (row >= count_) {
        return false;
    }
    if (stride_ > 0U && src && data_) {
        uint8_t* dst = data_ + static_cast<size_t>(row) * stride_;
        if (dst != src) {
            if (trivially_relocatable_) {
                std::memcpy(dst, src, elem_size_);
            } else if (vtable_.copy_construct && vtable_.move_construct && vtable_.destruct &&
                       allocator_) {
                // Strong exception safety: copy into temporary buffer before destroying dst.
                const size_t align = std::max<size_t>(elem_align_, 16U);
                void* tmp = allocator_->allocate(stride_, align);
                if (!tmp) {
                    return false;
                }
                try {
                    vtable_.copy_construct(tmp, src);
                } catch (...) {
                    allocator_->deallocate(tmp, stride_, align);
                    throw;
                }
                vtable_.destruct(dst);
                vtable_.move_construct(dst, tmp);
                vtable_.destruct(tmp);
                allocator_->deallocate(tmp, stride_, align);
            } else {
                return false;
            }
        }
    }
    changed_ticks_[row] = tick;
    return true;
}

bool BlobColumn::overwrite_move(uint32_t row, void* src, Tick tick) {
    if (row >= count_) {
        return false;
    }
    if (stride_ > 0U && src && data_) {
        uint8_t* dst = data_ + static_cast<size_t>(row) * stride_;
        if (dst != src) {
            if (trivially_relocatable_) {
                std::memcpy(dst, src, elem_size_);
            } else if (vtable_.move_construct && vtable_.destruct) {
                vtable_.destruct(dst);
                vtable_.move_construct(dst, src);
            } else {
                return false;
            }
        }
    }
    changed_ticks_[row] = tick;
    return true;
}

void BlobColumn::swap_remove(uint32_t row) noexcept {
    if (row >= count_) {
        return;
    }
    const uint32_t last = count_ - 1U;
    if (stride_ > 0U && data_) {
        uint8_t* dst = data_ + static_cast<size_t>(row) * stride_;
        if (row != last) {
            uint8_t* src = data_ + static_cast<size_t>(last) * stride_;
            if (trivially_relocatable_) {
                std::memcpy(dst, src, elem_size_);
            } else if (vtable_.destruct && vtable_.move_construct) {
                vtable_.destruct(dst);
                vtable_.move_construct(dst, src);
                vtable_.destruct(src);
            }
        } else if (!trivially_relocatable_ && vtable_.destruct) {
            vtable_.destruct(dst);
        }
    }
    if (row != last) {
        added_ticks_[row] = added_ticks_[last];
        changed_ticks_[row] = changed_ticks_[last];
    }
    added_ticks_.pop_back();
    changed_ticks_.pop_back();
    --count_;
}

void BlobColumn::clear() noexcept {
    if (stride_ > 0U && data_ && !trivially_relocatable_ && vtable_.destruct) {
        for (uint32_t i = 0U; i < count_; ++i) {
            vtable_.destruct(data_ + static_cast<size_t>(i) * stride_);
        }
    }
    count_ = 0U;
    added_ticks_.clear();
    changed_ticks_.clear();
}

void BlobColumn::clamp_ticks(Tick current_tick) noexcept {
    const Tick clamped_raw = static_cast<Tick>(current_tick - kTickWrapThreshold);
    const Tick clamped = clamped_raw == 0U ? 1U : clamped_raw;
    for (Tick& t : added_ticks_) {
        if (t != 0U && static_cast<uint32_t>(current_tick - t) > kTickWrapThreshold) {
            t = clamped;
        }
    }
    for (Tick& t : changed_ticks_) {
        if (t != 0U && static_cast<uint32_t>(current_tick - t) > kTickWrapThreshold) {
            t = clamped;
        }
    }
}

void* BlobColumn::at(uint32_t row) noexcept {
    if (row >= count_ || stride_ == 0U || !data_) {
        return nullptr;
    }
    return data_ + static_cast<size_t>(row) * stride_;
}

const void* BlobColumn::at(uint32_t row) const noexcept {
    if (row >= count_ || stride_ == 0U || !data_) {
        return nullptr;
    }
    return data_ + static_cast<size_t>(row) * stride_;
}

// --- SparseSetStorage ---

SparseSetStorage::SparseSetStorage(const ComponentMeta& meta, core::IAllocator* allocator) noexcept
    : column_(meta, allocator) {}

bool SparseSetStorage::insert_copy(Entity entity, const void* src, Tick tick) {
    if (!entity.is_valid()) {
        return false;
    }
    if (contains(entity)) {
        return column_.overwrite_copy(sparse_[entity.index], src, tick);
    }
    if (entity.index >= sparse_.size()) {
        sparse_.resize(static_cast<size_t>(entity.index) + 1U, kInvalidDense);
    }
    dense_.reserve(dense_.size() + 1U);
    if (!column_.push_copy(src, tick)) {
        return false;
    }
    sparse_[entity.index] = static_cast<uint32_t>(dense_.size());
    dense_.push_back(entity);
    return true;
}

bool SparseSetStorage::insert_move(Entity entity, void* src, Tick tick) {
    if (!entity.is_valid()) {
        return false;
    }
    if (contains(entity)) {
        return column_.overwrite_move(sparse_[entity.index], src, tick);
    }
    if (entity.index >= sparse_.size()) {
        sparse_.resize(static_cast<size_t>(entity.index) + 1U, kInvalidDense);
    }
    dense_.reserve(dense_.size() + 1U);
    if (!column_.push_move(src, tick)) {
        return false;
    }
    sparse_[entity.index] = static_cast<uint32_t>(dense_.size());
    dense_.push_back(entity);
    return true;
}

bool SparseSetStorage::remove(Entity entity) noexcept {
    if (!contains(entity)) {
        return false;
    }
    const uint32_t dense_idx = sparse_[entity.index];
    const uint32_t last_idx = static_cast<uint32_t>(dense_.size() - 1U);
    if (dense_idx != last_idx) {
        const Entity moved = dense_[last_idx];
        dense_[dense_idx] = moved;
        sparse_[moved.index] = dense_idx;
    }
    dense_.pop_back();
    sparse_[entity.index] = kInvalidDense;
    column_.swap_remove(dense_idx);
    return true;
}

bool SparseSetStorage::contains(Entity entity) const noexcept {
    if (!entity.is_valid() || entity.index >= sparse_.size()) {
        return false;
    }
    const uint32_t dense_idx = sparse_[entity.index];
    return dense_idx != kInvalidDense && dense_idx < dense_.size() && dense_[dense_idx] == entity;
}

void* SparseSetStorage::get(Entity entity) noexcept {
    return contains(entity) ? column_.at(sparse_[entity.index]) : nullptr;
}

const void* SparseSetStorage::get(Entity entity) const noexcept {
    return contains(entity) ? column_.at(sparse_[entity.index]) : nullptr;
}

Tick SparseSetStorage::added_tick(Entity entity) const noexcept {
    return contains(entity) ? column_.added_tick(sparse_[entity.index]) : 0U;
}

Tick SparseSetStorage::changed_tick(Entity entity) const noexcept {
    return contains(entity) ? column_.changed_tick(sparse_[entity.index]) : 0U;
}

void SparseSetStorage::mark_changed(Entity entity, Tick tick) noexcept {
    if (contains(entity)) {
        column_.mark_changed(sparse_[entity.index], tick);
    }
}

} // namespace astral::world
