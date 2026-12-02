#pragma once

#include "astral/core/result.hpp"
#include "astral/platform/input.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace astral::platform {

enum class WindowMode : uint8_t {
    Windowed = 0,
    BorderlessFullscreen,
    Headless,
};

struct PlatformDesc {
    bool headless = false;
    bool enable_gamepad = true;
};

struct WindowDesc {
    std::string title = "AstralEngine v4";
    uint32_t width = 1280U;
    uint32_t height = 720U;
    WindowMode mode = WindowMode::Windowed;
    bool resizable = true;
    bool vulkan_enabled = true;
};

class Window;

// RAII platform lifecycle context (wraps SDL3 privately in src/).
// Shared ownership with created Windows guarantees SDL stays alive until every Window closes.
class Platform {
public:
    Platform(Platform&& other) noexcept;
    Platform& operator=(Platform&& other) noexcept;
    ~Platform();

    Platform(const Platform&) = delete;
    Platform& operator=(const Platform&) = delete;

    [[nodiscard]] static core::Result<Platform> create(const PlatformDesc& desc = {});
    [[nodiscard]] bool is_headless() const noexcept;
    [[nodiscard]] bool is_valid() const noexcept { return impl_ != nullptr; }

private:
    friend class Window;
    struct Impl;
    explicit Platform(std::shared_ptr<Impl> impl) noexcept;
    std::shared_ptr<Impl> impl_;
};

// Concrete PIMPL window (zero SDL3 or Vulkan types in public header).
class Window {
public:
    Window(Window&& other) noexcept;
    Window& operator=(Window&& other) noexcept;
    ~Window();

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    [[nodiscard]] static core::Result<Window> create(Platform& platform,
                                                     const WindowDesc& desc = {});

    void poll_events(InputState& input);
    void request_close() noexcept;
    void set_title(std::string_view title);

    [[nodiscard]] bool should_close() const noexcept;
    [[nodiscard]] bool is_headless() const noexcept;
    [[nodiscard]] bool is_minimized() const noexcept;
    [[nodiscard]] uint32_t width() const noexcept;
    [[nodiscard]] uint32_t height() const noexcept;
    [[nodiscard]] uint32_t drawable_width() const noexcept;
    [[nodiscard]] uint32_t drawable_height() const noexcept;
    [[nodiscard]] float dpi_scale() const noexcept;

    // Zero-coupling Vulkan surface factory (opaque handles keep platform independent of rhi).
    [[nodiscard]] std::vector<std::string> required_vulkan_extensions() const;
    [[nodiscard]] core::Result<uint64_t>
    create_vulkan_surface(void* vk_instance, const void* vk_alloc_callbacks = nullptr) const;

private:
    friend class Platform;
    struct Impl;
    explicit Window(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

} // namespace astral::platform
