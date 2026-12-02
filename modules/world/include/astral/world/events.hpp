#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace astral::world {

class IEventChannel {
public:
    virtual ~IEventChannel() = default;
    virtual void advance_frame() = 0;
    virtual void clear() = 0;
};

// Double-buffered 2-frame pull event queue (Bevy Messages / Astral v3 Events pattern).
// Events emitted in frame N stay readable for the rest of frame N and all of frame N+1.
template <typename T>
class EventChannel final : public IEventChannel {
public:
    void push(T event) { current_.push_back(std::move(event)); }

    template <typename... Args>
    void emplace(Args&&... args) {
        current_.emplace_back(std::forward<Args>(args)...);
    }

    [[nodiscard]] std::span<const T> previous() const noexcept { return previous_; }
    [[nodiscard]] std::span<const T> current() const noexcept { return current_; }

    template <typename Fn>
    void for_each(Fn&& fn) const {
        for (const T& ev : previous_) {
            fn(ev);
        }
        for (const T& ev : current_) {
            fn(ev);
        }
    }

    [[nodiscard]] size_t total_count() const noexcept { return previous_.size() + current_.size(); }

    void advance_frame() override {
        previous_.clear();
        previous_.swap(current_);
    }

    void clear() override {
        previous_.clear();
        current_.clear();
    }

private:
    std::vector<T> previous_;
    std::vector<T> current_;
};

class EventRegistry {
public:
    template <typename T>
    EventChannel<T>& channel() {
        const std::type_index key(typeid(T));
        auto it = channels_.find(key);
        if (it == channels_.end()) {
            auto ptr = std::make_unique<EventChannel<T>>();
            auto* raw = ptr.get();
            channels_.emplace(key, std::move(ptr));
            return *raw;
        }
        return *static_cast<EventChannel<T>*>(it->second.get());
    }

    template <typename T>
    [[nodiscard]] const EventChannel<T>* find_channel() const noexcept {
        const auto it = channels_.find(std::type_index(typeid(T)));
        return it != channels_.end() ? static_cast<const EventChannel<T>*>(it->second.get())
                                     : nullptr;
    }

    template <typename T>
    void emit(T event) {
        channel<T>().push(std::move(event));
    }

    void advance_frame() {
        for (auto& [key, ch] : channels_) {
            (void)key;
            ch->advance_frame();
        }
    }

    void clear() {
        for (auto& [key, ch] : channels_) {
            (void)key;
            ch->clear();
        }
    }

private:
    std::unordered_map<std::type_index, std::unique_ptr<IEventChannel>> channels_;
};

} // namespace astral::world
