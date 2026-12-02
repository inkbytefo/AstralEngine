#pragma once

#include "astral/core/allocator.hpp"
#include "astral/world/entity.hpp"
#include "astral/world/events.hpp"

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>
#include <vector>

namespace astral::world {

class World;

// Zero-heap byte-packed deferred structural & event command queue backed by core::LinearArena
// (Bevy CommandQueue pattern — safe to record concurrently from parallel Schedule waves).
class CommandBuffer {
public:
    struct PendingEntity {
        uint32_t placeholder_id = 0xFFFFFFFFU;
        [[nodiscard]] constexpr bool is_valid() const noexcept {
            return placeholder_id != 0xFFFFFFFFU;
        }
    };

    explicit CommandBuffer(core::IAllocator& allocator, size_t arena_block_bytes = 64ULL * 1024ULL);
    ~CommandBuffer();

    CommandBuffer(const CommandBuffer&) = delete;
    CommandBuffer& operator=(const CommandBuffer&) = delete;

    [[nodiscard]] PendingEntity spawn();
    void despawn(Entity entity);
    void remove_component(Entity entity, ComponentId cid);
    void set_parent(Entity child, Entity parent);
    void set_parent(PendingEntity child, Entity parent);
    void set_parent(PendingEntity child, PendingEntity parent);

    void add_raw(Entity entity, ComponentId cid, const void* data, size_t size, size_t alignment,
                 void (*copy_fn)(void*, const void*), void (*dtor_fn)(void*) noexcept);
    void add_raw(PendingEntity pending, ComponentId cid, const void* data, size_t size,
                 size_t alignment, void (*copy_fn)(void*, const void*),
                 void (*dtor_fn)(void*) noexcept);

    template <typename T>
    void add(Entity entity, ComponentId cid, const T& value) {
        add_raw(
            entity, cid, &value, sizeof(T), alignof(T),
            [](void* dst, const void* src) { ::new (dst) T(*static_cast<const T*>(src)); },
            std::is_trivially_destructible_v<T>
                ? nullptr
                : +[](void* p) noexcept { static_cast<T*>(p)->~T(); });
    }

    template <typename T>
    void add(PendingEntity pending, ComponentId cid, const T& value) {
        add_raw(
            pending, cid, &value, sizeof(T), alignof(T),
            [](void* dst, const void* src) { ::new (dst) T(*static_cast<const T*>(src)); },
            std::is_trivially_destructible_v<T>
                ? nullptr
                : +[](void* p) noexcept { static_cast<T*>(p)->~T(); });
    }

    // Deferred thread-safe event emission flushed into World::events() at ApplyDeferred.
    template <typename T>
    void emit(T event) {
        using U = std::decay_t<T>;
        records_.reserve(records_.size() + 1U);
        void* mem = arena_.allocate(sizeof(U), alignof(U));
        if (!mem) {
            return;
        }
        ::new (mem) U(std::move(event));
        Record rec;
        rec.kind = OpKind::EmitEvent;
        rec.payload = mem;
        rec.emit_fn = [](EventRegistry& reg, void* raw) {
            reg.emit<U>(std::move(*static_cast<U*>(raw)));
        };
        rec.dtor_fn = std::is_trivially_destructible_v<U> ? nullptr : +[](void* p) noexcept {
            static_cast<U*>(p)->~U();
        };
        records_.push_back(rec);
    }

    void flush(World& world);
    void clear() noexcept;
    [[nodiscard]] size_t command_count() const noexcept { return records_.size(); }
    [[nodiscard]] bool empty() const noexcept { return records_.empty(); }

private:
    enum class OpKind : uint8_t {
        Spawn = 0,
        Despawn,
        AddComponent,
        RemoveComponent,
        SetParent,
        EmitEvent,
    };

    struct Record {
        OpKind kind = OpKind::Spawn;
        bool target_is_pending = false;
        bool parent_is_pending = false;
        Entity entity{};
        Entity parent{};
        uint32_t pending_id = 0xFFFFFFFFU;
        uint32_t parent_pending_id = 0xFFFFFFFFU;
        ComponentId cid = kInvalidComponentId;
        void* payload = nullptr;
        void (*emit_fn)(EventRegistry&, void*) = nullptr;
        void (*dtor_fn)(void*) noexcept = nullptr;
    };

    core::LinearArena arena_;
    std::vector<Record> records_;
    uint32_t next_placeholder_ = 0U;
};

} // namespace astral::world
