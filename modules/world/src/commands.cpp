#include "astral/world/commands.hpp"

#include "astral/world/world.hpp"

#include <cstring>

namespace astral::world {

CommandBuffer::CommandBuffer(core::IAllocator& allocator, size_t arena_block_bytes)
    : arena_(allocator, arena_block_bytes) {}

CommandBuffer::~CommandBuffer() {
    clear();
}

CommandBuffer::PendingEntity CommandBuffer::spawn() {
    const uint32_t id = next_placeholder_++;
    Record rec;
    rec.kind = OpKind::Spawn;
    rec.pending_id = id;
    records_.push_back(rec);
    return PendingEntity{id};
}

void CommandBuffer::despawn(Entity entity) {
    Record rec;
    rec.kind = OpKind::Despawn;
    rec.entity = entity;
    records_.push_back(rec);
}

void CommandBuffer::remove_component(Entity entity, ComponentId cid) {
    Record rec;
    rec.kind = OpKind::RemoveComponent;
    rec.entity = entity;
    rec.cid = cid;
    records_.push_back(rec);
}

void CommandBuffer::set_parent(Entity child, Entity parent) {
    Record rec;
    rec.kind = OpKind::SetParent;
    rec.entity = child;
    rec.parent = parent;
    records_.push_back(rec);
}

void CommandBuffer::set_parent(PendingEntity child, Entity parent) {
    Record rec;
    rec.kind = OpKind::SetParent;
    rec.target_is_pending = true;
    rec.pending_id = child.placeholder_id;
    rec.parent = parent;
    records_.push_back(rec);
}

void CommandBuffer::set_parent(PendingEntity child, PendingEntity parent) {
    Record rec;
    rec.kind = OpKind::SetParent;
    rec.target_is_pending = true;
    rec.parent_is_pending = true;
    rec.pending_id = child.placeholder_id;
    rec.parent_pending_id = parent.placeholder_id;
    records_.push_back(rec);
}

void CommandBuffer::add_raw(Entity entity, ComponentId cid, const void* data, size_t size,
                            size_t alignment, void (*copy_fn)(void*, const void*),
                            void (*dtor_fn)(void*) noexcept) {
    records_.reserve(records_.size() + 1U);
    void* mem = nullptr;
    if (size > 0U && data) {
        mem = arena_.allocate(size, alignment);
        if (!mem) {
            return;
        }
        if (copy_fn) {
            copy_fn(mem, data);
        } else {
            std::memcpy(mem, data, size);
        }
    }
    Record rec;
    rec.kind = OpKind::AddComponent;
    rec.entity = entity;
    rec.cid = cid;
    rec.payload = mem;
    rec.dtor_fn = dtor_fn;
    records_.push_back(rec);
}

void CommandBuffer::add_raw(PendingEntity pending, ComponentId cid, const void* data, size_t size,
                            size_t alignment, void (*copy_fn)(void*, const void*),
                            void (*dtor_fn)(void*) noexcept) {
    records_.reserve(records_.size() + 1U);
    void* mem = nullptr;
    if (size > 0U && data) {
        mem = arena_.allocate(size, alignment);
        if (!mem) {
            return;
        }
        if (copy_fn) {
            copy_fn(mem, data);
        } else {
            std::memcpy(mem, data, size);
        }
    }
    Record rec;
    rec.kind = OpKind::AddComponent;
    rec.target_is_pending = true;
    rec.pending_id = pending.placeholder_id;
    rec.cid = cid;
    rec.payload = mem;
    rec.dtor_fn = dtor_fn;
    records_.push_back(rec);
}

void CommandBuffer::flush(World& world) {
    std::vector<Entity> resolved(next_placeholder_, Entity{});
    for (Record& rec : records_) {
        switch (rec.kind) {
        case OpKind::Spawn:
            if (rec.pending_id < resolved.size()) {
                resolved[rec.pending_id] = world.spawn();
            }
            break;
        case OpKind::Despawn:
            world.despawn(rec.entity);
            break;
        case OpKind::AddComponent: {
            const Entity target =
                rec.target_is_pending
                    ? (rec.pending_id < resolved.size() ? resolved[rec.pending_id] : Entity{})
                    : rec.entity;
            if (target.is_valid()) {
                world.add_move_raw(target, rec.cid, rec.payload);
            }
            break;
        }
        case OpKind::RemoveComponent:
            world.remove_raw(rec.entity, rec.cid);
            break;
        case OpKind::SetParent: {
            const Entity child =
                rec.target_is_pending
                    ? (rec.pending_id < resolved.size() ? resolved[rec.pending_id] : Entity{})
                    : rec.entity;
            const Entity parent = rec.parent_is_pending ? (rec.parent_pending_id < resolved.size()
                                                               ? resolved[rec.parent_pending_id]
                                                               : Entity{})
                                                        : rec.parent;
            if (child.is_valid() && parent.is_valid()) {
                world.set_parent(child, parent);
            }
            break;
        }
        case OpKind::EmitEvent:
            if (rec.emit_fn && rec.payload) {
                rec.emit_fn(world.events(), rec.payload);
            }
            break;
        }
    }
    clear();
}

void CommandBuffer::clear() noexcept {
    for (Record& rec : records_) {
        if (rec.payload && rec.dtor_fn) {
            rec.dtor_fn(rec.payload);
        }
    }
    records_.clear();
    arena_.reset();
    next_placeholder_ = 0U;
}

} // namespace astral::world
