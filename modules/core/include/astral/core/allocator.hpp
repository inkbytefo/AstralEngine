#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace astral::core {

class IAllocator {
public:
    virtual ~IAllocator() = default;
    [[nodiscard]] virtual void* allocate(size_t bytes,
                                         size_t alignment = alignof(std::max_align_t)) = 0;
    virtual void deallocate(void* ptr, size_t bytes,
                            size_t alignment = alignof(std::max_align_t)) noexcept = 0;
};

class SystemAllocator final : public IAllocator {
public:
    [[nodiscard]] void* allocate(size_t bytes,
                                 size_t alignment = alignof(std::max_align_t)) override;
    void deallocate(void* ptr, size_t bytes,
                    size_t alignment = alignof(std::max_align_t)) noexcept override;
};

struct MemoryTagStats {
    std::string_view name;
    size_t live_bytes = 0;
    size_t peak_bytes = 0;
    uint64_t total_allocations = 0;
};

// Parent-chained named memory tracker (LumixEngine TagAllocator pattern).
class TagAllocator final : public IAllocator {
public:
    TagAllocator(std::string_view name, IAllocator& backing,
                 TagAllocator* parent = nullptr) noexcept;

    [[nodiscard]] void* allocate(size_t bytes,
                                 size_t alignment = alignof(std::max_align_t)) override;
    void deallocate(void* ptr, size_t bytes,
                    size_t alignment = alignof(std::max_align_t)) noexcept override;

    [[nodiscard]] MemoryTagStats stats() const noexcept;
    [[nodiscard]] std::string_view name() const noexcept { return name_; }
    [[nodiscard]] TagAllocator* parent() const noexcept { return parent_; }

private:
    void record_alloc(size_t bytes) noexcept;
    void record_free(size_t bytes) noexcept;

    std::string_view name_;
    IAllocator& backing_;
    TagAllocator* parent_ = nullptr;
    std::atomic<size_t> live_bytes_{0};
    std::atomic<size_t> peak_bytes_{0};
    std::atomic<uint64_t> total_allocations_{0};
};

// Per-frame bump allocator (Filament 512 KiB LinearAllocatorArena pattern).
class LinearArena {
public:
    static constexpr size_t kDefaultBlockBytes = 512ULL * 1024ULL;

    explicit LinearArena(IAllocator& allocator, size_t block_bytes = kDefaultBlockBytes);
    ~LinearArena();

    LinearArena(const LinearArena&) = delete;
    LinearArena& operator=(const LinearArena&) = delete;

    [[nodiscard]] void* allocate(size_t bytes, size_t alignment = alignof(std::max_align_t));

    template <typename T, typename... Args>
    [[nodiscard]] T* emplace(Args&&... args) {
        static_assert(std::is_trivially_destructible_v<T>,
                      "LinearArena::emplace requires trivially destructible types");
        void* mem = allocate(sizeof(T), alignof(T));
        return mem ? ::new (mem) T(std::forward<Args>(args)...) : nullptr;
    }

    void reset() noexcept;
    [[nodiscard]] size_t used_bytes() const noexcept { return used_bytes_; }
    [[nodiscard]] size_t capacity_bytes() const noexcept { return capacity_bytes_; }

private:
    struct Block {
        uint8_t* data = nullptr;
        size_t size = 0;
        size_t alignment = 64U;
        size_t offset = 0;
    };

    bool add_block(size_t min_bytes, size_t alignment);

    IAllocator& allocator_;
    size_t block_bytes_ = kDefaultBlockBytes;
    std::vector<Block> blocks_;
    size_t current_block_ = 0;
    size_t used_bytes_ = 0;
    size_t capacity_bytes_ = 0;
};

// Fixed-size slab freelist allocator for uniform objects (ADR-002).
class PoolAllocator {
public:
    PoolAllocator(IAllocator& backing, size_t slot_size,
                  size_t slot_alignment = alignof(std::max_align_t), size_t slots_per_slab = 256U);
    ~PoolAllocator();

    PoolAllocator(const PoolAllocator&) = delete;
    PoolAllocator& operator=(const PoolAllocator&) = delete;

    [[nodiscard]] void* allocate();
    void deallocate(void* ptr) noexcept;

    [[nodiscard]] size_t slot_size() const noexcept { return slot_size_; }
    [[nodiscard]] size_t live_count() const noexcept { return live_count_; }

private:
    bool grow_slab();

    IAllocator& backing_;
    size_t slot_size_ = 0;
    size_t slot_alignment_ = alignof(std::max_align_t);
    size_t slots_per_slab_ = 256U;
    std::vector<uint8_t*> slabs_;
    void* free_head_ = nullptr;
    size_t live_count_ = 0;
};

} // namespace astral::core
