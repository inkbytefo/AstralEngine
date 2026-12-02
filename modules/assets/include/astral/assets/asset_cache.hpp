#pragma once

#include "astral/core/asset_id.hpp"
#include "astral/core/job_system.hpp"
#include "astral/core/result.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <typeindex>
#include <unordered_map>

namespace astral::assets {

enum class AssetState : uint8_t {
    Unloaded = 0,
    Loading = 1,
    Ready = 2,
    Failed = 3,
};

struct AssetCacheStats {
    size_t loaded_count = 0U;
    size_t unreferenced_count = 0U;
    size_t live_bytes = 0U;
};

namespace detail {

// Once an entry reaches Ready/Failed, `type`, `payload`, `byte_size`, and `error_message`
// are immutable for the lifetime of any AssetHandle holding it.
struct AssetEntryBase {
    core::AssetId id{};
    std::string key;
    std::type_index type{typeid(void)};
    std::shared_ptr<void> payload;
    std::string error_message;
    size_t byte_size = 0U;
    std::atomic<uint32_t> strong_refs{0U};
    std::atomic<AssetState> state{AssetState::Unloaded};
    bool in_lru = false;
    std::list<std::string>::iterator lru_it;
};

// Shared state outliving AssetCache if handles or background Io loads survive cache teardown.
struct CacheState {
    mutable std::mutex mutex;
    mutable std::condition_variable cv;
    std::unordered_map<std::string, std::shared_ptr<AssetEntryBase>> entries;
    std::list<std::string> lru_unreferenced;
    size_t live_bytes = 0U;
    bool alive = true;
};

void add_entry_ref(const std::shared_ptr<CacheState>& state,
                   const std::shared_ptr<AssetEntryBase>& entry) noexcept;
void release_entry_ref(const std::shared_ptr<CacheState>& state,
                       const std::shared_ptr<AssetEntryBase>& entry) noexcept;
[[nodiscard]] std::string read_entry_error(const std::shared_ptr<CacheState>& state,
                                           const std::shared_ptr<AssetEntryBase>& entry);

} // namespace detail

// Ref-counted strong handle driving deterministic LRU eviction when refcount reaches 0 (ADR-010).
// Safe even if the owning AssetCache is destroyed before the handle is released.
template <typename T>
class AssetHandle {
public:
    AssetHandle() = default;
    AssetHandle(std::shared_ptr<detail::CacheState> state,
                std::shared_ptr<detail::AssetEntryBase> entry) noexcept
        : state_(std::move(state)), entry_(std::move(entry)) {}
    ~AssetHandle() { reset(); }

    AssetHandle(const AssetHandle& other) noexcept : state_(other.state_), entry_(other.entry_) {
        if (entry_) {
            detail::add_entry_ref(state_, entry_);
        }
    }
    AssetHandle& operator=(const AssetHandle& other) noexcept {
        if (this != &other) {
            reset();
            state_ = other.state_;
            entry_ = other.entry_;
            if (entry_) {
                detail::add_entry_ref(state_, entry_);
            }
        }
        return *this;
    }
    AssetHandle(AssetHandle&& other) noexcept = default;
    AssetHandle& operator=(AssetHandle&& other) noexcept {
        if (this != &other) {
            reset();
            state_ = std::move(other.state_);
            entry_ = std::move(other.entry_);
        }
        return *this;
    }

    void reset() noexcept {
        if (entry_) {
            detail::release_entry_ref(state_, entry_);
        }
        state_.reset();
        entry_.reset();
    }

    [[nodiscard]] bool valid() const noexcept { return entry_ != nullptr; }
    [[nodiscard]] core::AssetId id() const noexcept {
        return entry_ ? entry_->id : core::AssetId{};
    }
    [[nodiscard]] AssetState state() const noexcept {
        return entry_ ? entry_->state.load(std::memory_order_acquire) : AssetState::Unloaded;
    }
    [[nodiscard]] const T* get() const noexcept {
        if (!entry_ || entry_->state.load(std::memory_order_acquire) != AssetState::Ready ||
            entry_->type != std::type_index(typeid(T))) {
            return nullptr;
        }
        return static_cast<const T*>(entry_->payload.get());
    }
    [[nodiscard]] std::string error_message() const {
        return entry_ ? detail::read_entry_error(state_, entry_) : std::string{};
    }

private:
    std::shared_ptr<detail::CacheState> state_;
    std::shared_ptr<detail::AssetEntryBase> entry_;
};

// Thread-safe ref-counted asset cache with async loading & explicit LRU unloading (ADR-010).
class AssetCache {
public:
    AssetCache();
    ~AssetCache();

    AssetCache(const AssetCache&) = delete;
    AssetCache& operator=(const AssetCache&) = delete;

    template <typename T>
    [[nodiscard]] AssetHandle<T> insert_ready(core::AssetId id, std::shared_ptr<T> payload,
                                              size_t byte_size) {
        auto entry =
            insert_ready_erased(id, std::type_index(typeid(T)),
                                std::static_pointer_cast<void>(std::move(payload)), byte_size);
        return AssetHandle<T>(state_, std::move(entry));
    }

    template <typename T>
    [[nodiscard]] AssetHandle<T>
    load_async(core::AssetId id,
               std::function<core::Result<std::pair<std::shared_ptr<T>, size_t>>()> loader,
               core::JobSystem* jobs = nullptr) {
        ErasedLoader erased_loader;
        if (loader) {
            erased_loader = [fn = std::move(loader)]()
                -> core::Result<std::pair<std::shared_ptr<void>, size_t>> {
                auto r = fn();
                if (!r) {
                    return r.error();
                }
                return std::pair<std::shared_ptr<void>, size_t>{
                    std::static_pointer_cast<void>(std::move(r.value().first)), r.value().second};
            };
        }
        auto entry =
            load_async_erased(id, std::type_index(typeid(T)), std::move(erased_loader), jobs);
        return AssetHandle<T>(state_, std::move(entry));
    }

    template <typename T>
    [[nodiscard]] AssetHandle<T> acquire(core::AssetId id) {
        auto entry = acquire_erased(id, std::type_index(typeid(T)));
        return entry ? AssetHandle<T>(state_, std::move(entry)) : AssetHandle<T>{};
    }

    void wait_ready(core::AssetId id) const;
    [[nodiscard]] AssetState state(core::AssetId id) const noexcept;
    [[nodiscard]] uint32_t ref_count(core::AssetId id) const noexcept;
    [[nodiscard]] AssetCacheStats stats() const noexcept;

    // Evicts unreferenced (refcount == 0) LRU assets until live_bytes <= target_budget_bytes.
    size_t evict_unused(size_t target_budget_bytes = 0U);
    // Unloads a specific asset if its strong refcount is 0. Returns true if unloaded.
    bool unload(core::AssetId id);

private:
    using ErasedLoader = std::function<core::Result<std::pair<std::shared_ptr<void>, size_t>>()>;

    [[nodiscard]] std::shared_ptr<detail::AssetEntryBase>
    insert_ready_erased(core::AssetId id, std::type_index type, std::shared_ptr<void> payload,
                        size_t byte_size);
    [[nodiscard]] std::shared_ptr<detail::AssetEntryBase> load_async_erased(core::AssetId id,
                                                                            std::type_index type,
                                                                            ErasedLoader loader,
                                                                            core::JobSystem* jobs);
    [[nodiscard]] std::shared_ptr<detail::AssetEntryBase> acquire_erased(core::AssetId id,
                                                                         std::type_index type);

    std::shared_ptr<detail::CacheState> state_;
};

} // namespace astral::assets
