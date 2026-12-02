#include "astral/core/allocator.hpp"

#include <algorithm>
#include <bit>
#include <cassert>
#include <limits>
#include <new>

namespace astral::core {

namespace {

[[nodiscard]] size_t normalize_alignment(size_t alignment, size_t min_align) noexcept {
    const size_t clamped = std::max(alignment, min_align);
    if (clamped > (std::numeric_limits<size_t>::max() >> 1U)) {
        return min_align;
    }
    return std::bit_ceil(clamped);
}

[[nodiscard]] bool checked_align_up(size_t value, size_t alignment, size_t& out) noexcept {
    const size_t mask = alignment - 1U;
    if (value > std::numeric_limits<size_t>::max() - mask) {
        return false;
    }
    out = (value + mask) & ~mask;
    return true;
}

} // namespace

void* SystemAllocator::allocate(size_t bytes, size_t alignment) {
    if (bytes == 0U) {
        return nullptr;
    }
    const size_t align = normalize_alignment(alignment, alignof(std::max_align_t));
    return ::operator new(bytes, std::align_val_t{align});
}

void SystemAllocator::deallocate(void* ptr, size_t /*bytes*/, size_t alignment) noexcept {
    if (!ptr) {
        return;
    }
    const size_t align = normalize_alignment(alignment, alignof(std::max_align_t));
    ::operator delete(ptr, std::align_val_t{align});
}

TagAllocator::TagAllocator(std::string_view name, IAllocator& backing,
                           TagAllocator* parent) noexcept
    : name_(name), backing_(backing), parent_(parent) {}

void* TagAllocator::allocate(size_t bytes, size_t alignment) {
    void* ptr = backing_.allocate(bytes, alignment);
    if (ptr != nullptr) {
        record_alloc(bytes);
    }
    return ptr;
}

void TagAllocator::deallocate(void* ptr, size_t bytes, size_t alignment) noexcept {
    if (!ptr) {
        return;
    }
    backing_.deallocate(ptr, bytes, alignment);
    record_free(bytes);
}

void TagAllocator::record_alloc(size_t bytes) noexcept {
    total_allocations_.fetch_add(1U, std::memory_order_relaxed);
    const size_t now = live_bytes_.fetch_add(bytes, std::memory_order_relaxed) + bytes;
    size_t peak = peak_bytes_.load(std::memory_order_relaxed);
    while (now > peak && !peak_bytes_.compare_exchange_weak(peak, now, std::memory_order_relaxed)) {
    }
    if (parent_ != nullptr && static_cast<const IAllocator*>(parent_) != &backing_) {
        parent_->record_alloc(bytes);
    }
}

void TagAllocator::record_free(size_t bytes) noexcept {
    live_bytes_.fetch_sub(bytes, std::memory_order_relaxed);
    if (parent_ != nullptr && static_cast<const IAllocator*>(parent_) != &backing_) {
        parent_->record_free(bytes);
    }
}

MemoryTagStats TagAllocator::stats() const noexcept {
    return MemoryTagStats{
        name_,
        live_bytes_.load(std::memory_order_relaxed),
        peak_bytes_.load(std::memory_order_relaxed),
        total_allocations_.load(std::memory_order_relaxed),
    };
}

LinearArena::LinearArena(IAllocator& allocator, size_t block_bytes)
    : allocator_(allocator), block_bytes_(std::max<size_t>(block_bytes, 4096U)) {
    (void)add_block(block_bytes_, 64U);
}

LinearArena::~LinearArena() {
    for (const Block& b : blocks_) {
        allocator_.deallocate(b.data, b.size, b.alignment);
    }
}

bool LinearArena::add_block(size_t min_bytes, size_t alignment) {
    const size_t block_align = normalize_alignment(alignment, 64U);
    size_t rounded = 0U;
    if (!checked_align_up(min_bytes, block_align, rounded)) {
        return false;
    }
    const size_t alloc_size = std::max(block_bytes_, rounded);
    blocks_.reserve(blocks_.size() + 1U);
    auto* mem = static_cast<uint8_t*>(allocator_.allocate(alloc_size, block_align));
    if (!mem) {
        return false;
    }
    blocks_.push_back(Block{mem, alloc_size, block_align, 0U});
    capacity_bytes_ += alloc_size;
    return true;
}

void* LinearArena::allocate(size_t bytes, size_t alignment) {
    if (bytes == 0U) {
        return nullptr;
    }
    const size_t align = normalize_alignment(alignment, 1U);
    if (bytes > std::numeric_limits<size_t>::max() - align) {
        return nullptr;
    }
    if (blocks_.empty() && !add_block(bytes, align)) {
        return nullptr;
    }

    while (true) {
        Block& block = blocks_[current_block_];
        const uintptr_t base_addr = reinterpret_cast<uintptr_t>(block.data);
        const uintptr_t cur_addr = base_addr + block.offset;
        size_t aligned_addr_sz = 0U;
        if (checked_align_up(static_cast<size_t>(cur_addr), align, aligned_addr_sz)) {
            const size_t aligned_offset = aligned_addr_sz - static_cast<size_t>(base_addr);
            if (aligned_offset <= block.size && bytes <= block.size - aligned_offset) {
                void* ptr = block.data + aligned_offset;
                used_bytes_ += (aligned_offset + bytes) - block.offset;
                block.offset = aligned_offset + bytes;
                return ptr;
            }
        }
        if (current_block_ + 1U < blocks_.size()) {
            ++current_block_;
            blocks_[current_block_].offset = 0U;
        } else {
            if (!add_block(bytes, align)) {
                return nullptr;
            }
            current_block_ = blocks_.size() - 1U;
        }
    }
}

void LinearArena::reset() noexcept {
    for (Block& b : blocks_) {
        b.offset = 0U;
    }
    current_block_ = 0U;
    used_bytes_ = 0U;
}

PoolAllocator::PoolAllocator(IAllocator& backing, size_t slot_size, size_t slot_alignment,
                             size_t slots_per_slab)
    : backing_(backing), slot_alignment_(normalize_alignment(slot_alignment, alignof(void*))),
      slots_per_slab_(std::max<size_t>(slots_per_slab, 1U)) {
    const size_t min_slot = std::max(slot_size, sizeof(void*));
    (void)checked_align_up(min_slot, slot_alignment_, slot_size_);
}

PoolAllocator::~PoolAllocator() {
    const size_t slab_bytes = slot_size_ * slots_per_slab_;
    for (uint8_t* slab : slabs_) {
        backing_.deallocate(slab, slab_bytes, slot_alignment_);
    }
}

bool PoolAllocator::grow_slab() {
    if (slot_size_ == 0U || slots_per_slab_ > std::numeric_limits<size_t>::max() / slot_size_) {
        return false;
    }
    const size_t slab_bytes = slot_size_ * slots_per_slab_;
    slabs_.reserve(slabs_.size() + 1U);
    auto* slab = static_cast<uint8_t*>(backing_.allocate(slab_bytes, slot_alignment_));
    if (!slab) {
        return false;
    }
    slabs_.push_back(slab);
    for (size_t i = 0U; i < slots_per_slab_; ++i) {
        uint8_t* slot = slab + i * slot_size_;
        *reinterpret_cast<void**>(slot) = free_head_;
        free_head_ = slot;
    }
    return true;
}

void* PoolAllocator::allocate() {
    if (!free_head_ && !grow_slab()) {
        return nullptr;
    }
    void* ptr = free_head_;
    free_head_ = *reinterpret_cast<void**>(ptr);
    ++live_count_;
    return ptr;
}

void PoolAllocator::deallocate(void* ptr) noexcept {
    if (!ptr) {
        return;
    }
    *reinterpret_cast<void**>(ptr) = free_head_;
    free_head_ = ptr;
    --live_count_;
}

} // namespace astral::core
