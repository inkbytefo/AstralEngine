#include "astral/assets/asset_cache.hpp"

#include <algorithm>

namespace astral::assets {

namespace detail {

namespace {

void complete_async_load(const std::shared_ptr<CacheState>& state,
                         const std::shared_ptr<AssetEntryBase>& entry,
                         core::Result<std::pair<std::shared_ptr<void>, size_t>> result) {
    if (!state || !entry) {
        return;
    }
    std::scoped_lock lock(state->mutex);
    if (!state->alive) {
        entry->error_message = "AssetCache destroyed before async load finished";
        entry->state.store(AssetState::Failed, std::memory_order_release);
        state->cv.notify_all();
        return;
    }
    const auto it = state->entries.find(entry->key);
    const bool still_current = (it != state->entries.end() && it->second.get() == entry.get());

    if (result.ok()) {
        entry->payload = std::move(result.value().first);
        entry->byte_size = result.value().second;
        entry->error_message.clear();
        if (still_current) {
            state->live_bytes += entry->byte_size;
        }
        entry->state.store(AssetState::Ready, std::memory_order_release);
    } else {
        entry->error_message = result.error().message;
        entry->state.store(AssetState::Failed, std::memory_order_release);
    }

    if (still_current && entry->strong_refs.load(std::memory_order_acquire) == 0U &&
        !entry->in_lru) {
        state->lru_unreferenced.push_back(entry->key);
        entry->lru_it = std::prev(state->lru_unreferenced.end());
        entry->in_lru = true;
    }
    state->cv.notify_all();
}

} // namespace

void add_entry_ref(const std::shared_ptr<CacheState>& state,
                   const std::shared_ptr<AssetEntryBase>& entry) noexcept {
    if (!entry) {
        return;
    }
    if (!state) {
        entry->strong_refs.fetch_add(1U, std::memory_order_acq_rel);
        return;
    }
    std::scoped_lock lock(state->mutex);
    if (state->alive && entry->in_lru) {
        state->lru_unreferenced.erase(entry->lru_it);
        entry->in_lru = false;
    }
    entry->strong_refs.fetch_add(1U, std::memory_order_acq_rel);
}

void release_entry_ref(const std::shared_ptr<CacheState>& state,
                       const std::shared_ptr<AssetEntryBase>& entry) noexcept {
    if (!entry) {
        return;
    }
    if (!state) {
        entry->strong_refs.fetch_sub(1U, std::memory_order_acq_rel);
        return;
    }
    std::scoped_lock lock(state->mutex);
    const uint32_t prev = entry->strong_refs.fetch_sub(1U, std::memory_order_acq_rel);
    if (prev == 1U && state->alive && !entry->in_lru &&
        entry->state.load(std::memory_order_acquire) != AssetState::Loading) {
        auto it = state->entries.find(entry->key);
        if (it != state->entries.end() && it->second.get() == entry.get()) {
            state->lru_unreferenced.push_back(entry->key);
            entry->lru_it = std::prev(state->lru_unreferenced.end());
            entry->in_lru = true;
        }
    }
}

std::string read_entry_error(const std::shared_ptr<CacheState>& state,
                             const std::shared_ptr<AssetEntryBase>& entry) {
    if (!entry) {
        return {};
    }
    if (!state) {
        return entry->error_message;
    }
    std::scoped_lock lock(state->mutex);
    return entry->error_message;
}

} // namespace detail

AssetCache::AssetCache() : state_(std::make_shared<detail::CacheState>()) {}

AssetCache::~AssetCache() {
    if (!state_) {
        return;
    }
    std::scoped_lock lock(state_->mutex);
    state_->alive = false;
    state_->lru_unreferenced.clear();
    state_->entries.clear();
    state_->live_bytes = 0U;
    state_->cv.notify_all();
}

std::shared_ptr<detail::AssetEntryBase>
AssetCache::insert_ready_erased(core::AssetId id, std::type_index type,
                                std::shared_ptr<void> payload, size_t byte_size) {
    const std::string key = id.to_string();
    auto entry = std::make_shared<detail::AssetEntryBase>();
    entry->id = id;
    entry->key = key;
    entry->type = type;
    entry->payload = std::move(payload);
    entry->byte_size = byte_size;
    entry->strong_refs.store(1U, std::memory_order_release);
    entry->state.store(AssetState::Ready, std::memory_order_release);

    std::scoped_lock lock(state_->mutex);
    if (auto it = state_->entries.find(key); it != state_->entries.end()) {
        auto& old = it->second;
        if (old->in_lru) {
            state_->lru_unreferenced.erase(old->lru_it);
            old->in_lru = false;
        }
        if (old->state.load(std::memory_order_acquire) == AssetState::Ready) {
            state_->live_bytes -= std::min(state_->live_bytes, old->byte_size);
        }
        // Replace slot with brand-new immutable entry so existing handles never race in get().
        it->second = entry;
    } else {
        state_->entries.emplace(key, entry);
    }
    state_->live_bytes += byte_size;
    state_->cv.notify_all();
    return entry;
}

std::shared_ptr<detail::AssetEntryBase> AssetCache::load_async_erased(core::AssetId id,
                                                                      std::type_index type,
                                                                      ErasedLoader loader,
                                                                      core::JobSystem* jobs) {
    const std::string key = id.to_string();
    if (!loader) {
        auto failed = std::make_shared<detail::AssetEntryBase>();
        failed->id = id;
        failed->key = key;
        failed->type = type;
        failed->error_message = "Null asset loader callback";
        failed->strong_refs.store(1U, std::memory_order_release);
        failed->state.store(AssetState::Failed, std::memory_order_release);
        return failed;
    }

    std::shared_ptr<detail::AssetEntryBase> entry;
    {
        std::scoped_lock lock(state_->mutex);
        if (auto it = state_->entries.find(key); it != state_->entries.end()) {
            auto& existing = it->second;
            const AssetState cur_state = existing->state.load(std::memory_order_acquire);
            if (existing->type == type && cur_state != AssetState::Failed) {
                if (existing->in_lru) {
                    state_->lru_unreferenced.erase(existing->lru_it);
                    existing->in_lru = false;
                }
                existing->strong_refs.fetch_add(1U, std::memory_order_acq_rel);
                return existing;
            }
            if (existing->type != type && cur_state != AssetState::Failed &&
                existing->strong_refs.load(std::memory_order_acquire) > 0U) {
                auto mismatch = std::make_shared<detail::AssetEntryBase>();
                mismatch->id = id;
                mismatch->key = key;
                mismatch->type = type;
                mismatch->error_message = "AssetId already loaded with a different type";
                mismatch->strong_refs.store(1U, std::memory_order_release);
                mismatch->state.store(AssetState::Failed, std::memory_order_release);
                return mismatch;
            }
            if (existing->in_lru) {
                state_->lru_unreferenced.erase(existing->lru_it);
                existing->in_lru = false;
            }
            if (cur_state == AssetState::Ready) {
                state_->live_bytes -= std::min(state_->live_bytes, existing->byte_size);
            }
            state_->entries.erase(it);
        }

        entry = std::make_shared<detail::AssetEntryBase>();
        entry->id = id;
        entry->key = key;
        entry->type = type;
        entry->strong_refs.store(1U, std::memory_order_release);
        entry->state.store(AssetState::Loading, std::memory_order_release);
        state_->entries.emplace(key, entry);
    }

    if (!jobs) {
        detail::complete_async_load(state_, entry, loader());
        return entry;
    }

    struct AsyncTask {
        std::shared_ptr<detail::CacheState> state;
        std::shared_ptr<detail::AssetEntryBase> entry;
        ErasedLoader loader;
    };
    auto* task = new AsyncTask{state_, entry, std::move(loader)};
    jobs->dispatch(
        [task]() {
            auto res = task->loader();
            detail::complete_async_load(task->state, task->entry, std::move(res));
            delete task;
        },
        nullptr, core::JobPool::Io);
    return entry;
}

std::shared_ptr<detail::AssetEntryBase> AssetCache::acquire_erased(core::AssetId id,
                                                                   std::type_index type) {
    std::scoped_lock lock(state_->mutex);
    auto it = state_->entries.find(id.to_string());
    if (it == state_->entries.end() || it->second->type != type) {
        return nullptr;
    }
    auto& e = it->second;
    if (e->in_lru) {
        state_->lru_unreferenced.erase(e->lru_it);
        e->in_lru = false;
    }
    e->strong_refs.fetch_add(1U, std::memory_order_acq_rel);
    return e;
}

void AssetCache::wait_ready(core::AssetId id) const {
    const std::string key = id.to_string();
    std::unique_lock lock(state_->mutex);
    state_->cv.wait(lock, [&]() {
        if (!state_->alive) {
            return true;
        }
        auto it = state_->entries.find(key);
        return it == state_->entries.end() ||
               it->second->state.load(std::memory_order_acquire) != AssetState::Loading;
    });
}

AssetState AssetCache::state(core::AssetId id) const noexcept {
    std::scoped_lock lock(state_->mutex);
    auto it = state_->entries.find(id.to_string());
    return it != state_->entries.end() ? it->second->state.load(std::memory_order_acquire)
                                       : AssetState::Unloaded;
}

uint32_t AssetCache::ref_count(core::AssetId id) const noexcept {
    std::scoped_lock lock(state_->mutex);
    auto it = state_->entries.find(id.to_string());
    return it != state_->entries.end() ? it->second->strong_refs.load(std::memory_order_acquire)
                                       : 0U;
}

AssetCacheStats AssetCache::stats() const noexcept {
    std::scoped_lock lock(state_->mutex);
    return AssetCacheStats{state_->entries.size(), state_->lru_unreferenced.size(),
                           state_->live_bytes};
}

size_t AssetCache::evict_unused(size_t target_budget_bytes) {
    std::scoped_lock lock(state_->mutex);
    size_t evicted = 0U;
    while (!state_->lru_unreferenced.empty() &&
           (target_budget_bytes == 0U || state_->live_bytes > target_budget_bytes)) {
        const std::string key = state_->lru_unreferenced.front();
        state_->lru_unreferenced.pop_front();
        auto it = state_->entries.find(key);
        if (it == state_->entries.end()) {
            continue;
        }
        auto& e = it->second;
        e->in_lru = false;
        if (e->strong_refs.load(std::memory_order_acquire) != 0U ||
            e->state.load(std::memory_order_acquire) == AssetState::Loading) {
            continue;
        }
        if (e->state.load(std::memory_order_acquire) == AssetState::Ready) {
            state_->live_bytes -= std::min(state_->live_bytes, e->byte_size);
        }
        e->payload.reset();
        e->state.store(AssetState::Unloaded, std::memory_order_release);
        state_->entries.erase(it);
        ++evicted;
    }
    return evicted;
}

bool AssetCache::unload(core::AssetId id) {
    std::scoped_lock lock(state_->mutex);
    auto it = state_->entries.find(id.to_string());
    if (it == state_->entries.end()) {
        return false;
    }
    auto& e = it->second;
    if (e->strong_refs.load(std::memory_order_acquire) != 0U ||
        e->state.load(std::memory_order_acquire) == AssetState::Loading) {
        return false;
    }
    if (e->in_lru) {
        state_->lru_unreferenced.erase(e->lru_it);
        e->in_lru = false;
    }
    if (e->state.load(std::memory_order_acquire) == AssetState::Ready) {
        state_->live_bytes -= std::min(state_->live_bytes, e->byte_size);
    }
    e->payload.reset();
    e->state.store(AssetState::Unloaded, std::memory_order_release);
    state_->entries.erase(it);
    return true;
}

} // namespace astral::assets
