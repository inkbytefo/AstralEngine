#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace astral::core {

template <typename Tag>
struct Handle {
    static constexpr uint32_t kInvalidIndex = 0xFFFFFFFFU;
    static constexpr uint32_t kInvalidGeneration = 0U;

    uint32_t index = kInvalidIndex;
    uint32_t generation = kInvalidGeneration;

    [[nodiscard]] constexpr bool is_valid() const noexcept {
        return index != kInvalidIndex && generation != kInvalidGeneration;
    }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return is_valid(); }

    [[nodiscard]] constexpr uint64_t pack() const noexcept {
        return (static_cast<uint64_t>(generation) << 32U) | static_cast<uint64_t>(index);
    }

    [[nodiscard]] static constexpr Handle unpack(uint64_t raw) noexcept {
        return Handle{static_cast<uint32_t>(raw & 0xFFFFFFFFULL),
                      static_cast<uint32_t>(raw >> 32U)};
    }

    [[nodiscard]] constexpr bool operator==(const Handle&) const noexcept = default;
    [[nodiscard]] constexpr auto operator<=>(const Handle&) const noexcept = default;
};

// Handle-preserving slot reservation (Fyrox Ticket<T> pattern) for undo/redo & hot-reload.
template <typename Tag>
struct Ticket {
    uint32_t index = Handle<Tag>::kInvalidIndex;
    uint32_t generation = Handle<Tag>::kInvalidGeneration;

    [[nodiscard]] constexpr bool is_valid() const noexcept {
        return index != Handle<Tag>::kInvalidIndex && generation != Handle<Tag>::kInvalidGeneration;
    }
    [[nodiscard]] constexpr Handle<Tag> handle() const noexcept {
        return Handle<Tag>{index, generation};
    }
};

// Paged generational HandlePool with intrusive zero-alloc freelist:
// - growth never invalidates existing slot addresses
// - destroy() and forget_ticket() are strictly noexcept and allocation-free
template <typename T, typename Tag, uint32_t kPageShift = 10U>
class HandlePool {
public:
    static constexpr uint32_t kPageSize = 1U << kPageShift;
    static constexpr uint32_t kPageMask = kPageSize - 1U;

    HandlePool() = default;

    template <typename... Args>
    [[nodiscard]] Handle<Tag> emplace(Args&&... args) {
        const bool from_free = (free_head_ != Handle<Tag>::kInvalidIndex);
        const uint32_t idx = from_free ? free_head_ : next_index_;
        if (!from_free) {
            ensure_page(idx);
        }
        Slot& slot = slot_at(idx);
        const uint32_t gen =
            slot.generation == Handle<Tag>::kInvalidGeneration ? 1U : slot.generation;
        slot.value.emplace(std::forward<Args>(args)...);
        // Commit index consumption only after value construction succeeds.
        slot.generation = gen;
        slot.reserved = false;
        if (from_free) {
            free_head_ = slot.next_free;
            slot.next_free = Handle<Tag>::kInvalidIndex;
        } else {
            ++next_index_;
        }
        ++live_count_;
        return Handle<Tag>{idx, slot.generation};
    }

    bool destroy(Handle<Tag> h) noexcept {
        Slot* slot = resolve_slot(h);
        if (!slot) {
            return false;
        }
        slot->value.reset();
        slot->reserved = false;
        bump_generation(slot->generation);
        slot->next_free = free_head_;
        free_head_ = h.index;
        --live_count_;
        return true;
    }

    // Removes value while reserving its exact slot + generation for put_back().
    [[nodiscard]] std::optional<std::pair<Ticket<Tag>, T>> take_reserve(Handle<Tag> h) {
        Slot* slot = resolve_slot(h);
        if (!slot) {
            return std::nullopt;
        }
        T extracted = std::move(*slot->value);
        slot->value.reset();
        slot->reserved = true;
        --live_count_;
        return std::make_pair(Ticket<Tag>{h.index, h.generation}, std::move(extracted));
    }

    [[nodiscard]] Handle<Tag> put_back(Ticket<Tag> ticket, T value) {
        if (!ticket.is_valid() || ticket.index >= next_index_) {
            return Handle<Tag>{};
        }
        Slot& slot = slot_at(ticket.index);
        if (!slot.reserved || slot.generation != ticket.generation || slot.value.has_value()) {
            return Handle<Tag>{};
        }
        slot.value.emplace(std::move(value));
        slot.reserved = false;
        ++live_count_;
        return ticket.handle();
    }

    void forget_ticket(Ticket<Tag> ticket) noexcept {
        if (!ticket.is_valid() || ticket.index >= next_index_) {
            return;
        }
        Slot& slot = slot_at(ticket.index);
        if (!slot.reserved || slot.generation != ticket.generation) {
            return;
        }
        slot.reserved = false;
        bump_generation(slot.generation);
        slot.next_free = free_head_;
        free_head_ = ticket.index;
    }

    [[nodiscard]] bool is_alive(Handle<Tag> h) const noexcept { return resolve_slot(h) != nullptr; }

    [[nodiscard]] T* get(Handle<Tag> h) noexcept {
        Slot* slot = resolve_slot(h);
        return slot ? &(*slot->value) : nullptr;
    }

    [[nodiscard]] const T* get(Handle<Tag> h) const noexcept {
        const Slot* slot = resolve_slot(h);
        return slot ? &(*slot->value) : nullptr;
    }

    template <typename Fn>
    void for_each(Fn&& fn) {
        for (uint32_t i = 0; i < next_index_; ++i) {
            Slot& s = slot_at(i);
            if (s.value.has_value()) {
                fn(Handle<Tag>{i, s.generation}, *s.value);
            }
        }
    }

    template <typename Fn>
    void for_each(Fn&& fn) const {
        for (uint32_t i = 0; i < next_index_; ++i) {
            const Slot& s = slot_at(i);
            if (s.value.has_value()) {
                fn(Handle<Tag>{i, s.generation}, *s.value);
            }
        }
    }

    [[nodiscard]] uint32_t size() const noexcept { return live_count_; }
    [[nodiscard]] bool empty() const noexcept { return live_count_ == 0U; }

private:
    struct Slot {
        std::optional<T> value;
        uint32_t generation = 1U;
        uint32_t next_free = Handle<Tag>::kInvalidIndex;
        bool reserved = false;
    };

    static void bump_generation(uint32_t& gen) noexcept {
        ++gen;
        if (gen == Handle<Tag>::kInvalidGeneration) {
            gen = 1U;
        }
    }

    void ensure_page(uint32_t idx) {
        const size_t page_idx = static_cast<size_t>(idx >> kPageShift);
        while (pages_.size() <= page_idx) {
            pages_.push_back(std::make_unique<std::array<Slot, kPageSize>>());
        }
    }

    [[nodiscard]] Slot& slot_at(uint32_t idx) noexcept {
        return (*pages_[static_cast<size_t>(idx >> kPageShift)])[idx & kPageMask];
    }

    [[nodiscard]] const Slot& slot_at(uint32_t idx) const noexcept {
        return (*pages_[static_cast<size_t>(idx >> kPageShift)])[idx & kPageMask];
    }

    [[nodiscard]] Slot* resolve_slot(Handle<Tag> h) noexcept {
        if (!h.is_valid() || h.index >= next_index_) {
            return nullptr;
        }
        Slot& s = slot_at(h.index);
        if (s.generation != h.generation || !s.value.has_value()) {
            return nullptr;
        }
        return &s;
    }

    [[nodiscard]] const Slot* resolve_slot(Handle<Tag> h) const noexcept {
        if (!h.is_valid() || h.index >= next_index_) {
            return nullptr;
        }
        const Slot& s = slot_at(h.index);
        if (s.generation != h.generation || !s.value.has_value()) {
            return nullptr;
        }
        return &s;
    }

    std::vector<std::unique_ptr<std::array<Slot, kPageSize>>> pages_;
    uint32_t free_head_ = Handle<Tag>::kInvalidIndex;
    uint32_t next_index_ = 0;
    uint32_t live_count_ = 0;
};

} // namespace astral::core
