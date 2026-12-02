#include "astral/platform/window.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <cstdint>
#include <deque>
#include <mutex>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace astral::platform {

namespace {

struct SdlRuntimeState {
    std::mutex mutex;
    uint32_t video_refs = 0;
    uint32_t gamepad_refs = 0;
};

SdlRuntimeState& sdl_state() {
    static SdlRuntimeState state;
    return state;
}

[[nodiscard]] KeyCode translate_scancode(SDL_Scancode sc) noexcept {
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) {
        return static_cast<KeyCode>(static_cast<uint16_t>(KeyCode::A) +
                                    static_cast<uint16_t>(sc - SDL_SCANCODE_A));
    }
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) {
        return static_cast<KeyCode>(static_cast<uint16_t>(KeyCode::Num1) +
                                    static_cast<uint16_t>(sc - SDL_SCANCODE_1));
    }
    if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12) {
        return static_cast<KeyCode>(static_cast<uint16_t>(KeyCode::F1) +
                                    static_cast<uint16_t>(sc - SDL_SCANCODE_F1));
    }
    switch (sc) {
    case SDL_SCANCODE_0:
        return KeyCode::Num0;
    case SDL_SCANCODE_SPACE:
        return KeyCode::Space;
    case SDL_SCANCODE_RETURN:
        return KeyCode::Enter;
    case SDL_SCANCODE_ESCAPE:
        return KeyCode::Escape;
    case SDL_SCANCODE_TAB:
        return KeyCode::Tab;
    case SDL_SCANCODE_BACKSPACE:
        return KeyCode::Backspace;
    case SDL_SCANCODE_LSHIFT:
        return KeyCode::LeftShift;
    case SDL_SCANCODE_RSHIFT:
        return KeyCode::RightShift;
    case SDL_SCANCODE_LCTRL:
        return KeyCode::LeftCtrl;
    case SDL_SCANCODE_RCTRL:
        return KeyCode::RightCtrl;
    case SDL_SCANCODE_LALT:
        return KeyCode::LeftAlt;
    case SDL_SCANCODE_RALT:
        return KeyCode::RightAlt;
    case SDL_SCANCODE_UP:
        return KeyCode::Up;
    case SDL_SCANCODE_DOWN:
        return KeyCode::Down;
    case SDL_SCANCODE_LEFT:
        return KeyCode::Left;
    case SDL_SCANCODE_RIGHT:
        return KeyCode::Right;
    default:
        return KeyCode::Unknown;
    }
}

[[nodiscard]] MouseButton translate_mouse_button(Uint8 btn) noexcept {
    switch (btn) {
    case SDL_BUTTON_LEFT:
        return MouseButton::Left;
    case SDL_BUTTON_MIDDLE:
        return MouseButton::Middle;
    case SDL_BUTTON_RIGHT:
        return MouseButton::Right;
    case SDL_BUTTON_X1:
        return MouseButton::X1;
    case SDL_BUTTON_X2:
        return MouseButton::X2;
    default:
        return MouseButton::Count;
    }
}

[[nodiscard]] GamepadButton translate_gamepad_button(Uint8 btn) noexcept {
    switch (btn) {
    case SDL_GAMEPAD_BUTTON_SOUTH:
        return GamepadButton::South;
    case SDL_GAMEPAD_BUTTON_EAST:
        return GamepadButton::East;
    case SDL_GAMEPAD_BUTTON_WEST:
        return GamepadButton::West;
    case SDL_GAMEPAD_BUTTON_NORTH:
        return GamepadButton::North;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
        return GamepadButton::LeftShoulder;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
        return GamepadButton::RightShoulder;
    case SDL_GAMEPAD_BUTTON_START:
        return GamepadButton::Start;
    case SDL_GAMEPAD_BUTTON_BACK:
        return GamepadButton::Back;
    case SDL_GAMEPAD_BUTTON_DPAD_UP:
        return GamepadButton::DPadUp;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
        return GamepadButton::DPadDown;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
        return GamepadButton::DPadLeft;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
        return GamepadButton::DPadRight;
    default:
        return GamepadButton::Count;
    }
}

[[nodiscard]] GamepadAxis translate_gamepad_axis(Uint8 axis) noexcept {
    switch (axis) {
    case SDL_GAMEPAD_AXIS_LEFTX:
        return GamepadAxis::LeftX;
    case SDL_GAMEPAD_AXIS_LEFTY:
        return GamepadAxis::LeftY;
    case SDL_GAMEPAD_AXIS_RIGHTX:
        return GamepadAxis::RightX;
    case SDL_GAMEPAD_AXIS_RIGHTY:
        return GamepadAxis::RightY;
    case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:
        return GamepadAxis::LeftTrigger;
    case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:
        return GamepadAxis::RightTrigger;
    default:
        return GamepadAxis::Count;
    }
}

template <typename HandleT>
[[nodiscard]] uint64_t pack_vk_handle(HandleT h) noexcept {
    if constexpr (std::is_pointer_v<HandleT>) {
        return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(h));
    } else {
        return static_cast<uint64_t>(h);
    }
}

} // namespace

struct Window::Impl {
    std::shared_ptr<Platform::Impl> platform;
    SDL_Window* sdl_window = nullptr;
    SDL_WindowID window_id = 0;
    std::deque<SDL_Event> pending_events;
    uint32_t width = 1280U;
    uint32_t height = 720U;
    uint32_t drawable_width = 1280U;
    uint32_t drawable_height = 720U;
    float dpi_scale = 1.0f;
    bool headless = false;
    bool should_close = false;
    bool minimized = false;
    bool vulkan_enabled = false;

    ~Impl();
    void refresh_metrics() noexcept;
    void apply_event(const SDL_Event& ev, InputState& input);
};

struct Platform::Impl {
    bool headless = false;
    bool initialized_video = false;
    bool initialized_gamepad = false;
    std::unordered_map<SDL_JoystickID, SDL_Gamepad*> gamepads;
    std::unordered_map<SDL_WindowID, Window::Impl*> windows;

    ~Impl() {
        for (auto& [id, pad] : gamepads) {
            (void)id;
            SDL_CloseGamepad(pad);
        }
        gamepads.clear();

        const bool did_init = initialized_video || initialized_gamepad;
        if (!did_init) {
            return;
        }
        auto& st = sdl_state();
        std::scoped_lock lock(st.mutex);
        if (initialized_gamepad && st.gamepad_refs > 0U) {
            --st.gamepad_refs;
            if (st.gamepad_refs == 0U) {
                SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
            }
        }
        if (initialized_video && st.video_refs > 0U) {
            --st.video_refs;
            if (st.video_refs == 0U) {
                SDL_QuitSubSystem(SDL_INIT_VIDEO);
            }
        }
        if (st.video_refs == 0U && st.gamepad_refs == 0U) {
            SDL_Quit();
        }
    }

    void open_connected_gamepads() {
        if (!initialized_gamepad) {
            return;
        }
        int count = 0;
        SDL_JoystickID* ids = SDL_GetGamepads(&count);
        if (!ids) {
            return;
        }
        for (int i = 0; i < count; ++i) {
            open_gamepad(ids[i]);
        }
        SDL_free(ids);
    }

    void open_gamepad(SDL_JoystickID id) {
        if (!initialized_gamepad || gamepads.contains(id)) {
            return;
        }
        if (SDL_Gamepad* pad = SDL_OpenGamepad(id)) {
            gamepads.emplace(id, pad);
        }
    }

    void close_gamepad(SDL_JoystickID id) {
        const auto it = gamepads.find(id);
        if (it != gamepads.end()) {
            SDL_CloseGamepad(it->second);
            gamepads.erase(it);
        }
    }

    // Pumps SDL's global queue once and routes each event to its owning Window::Impl.
    void pump_sdl_events() {
        if (headless || !initialized_video) {
            return;
        }
        SDL_Event ev{};
        while (SDL_PollEvent(&ev)) {
            route_event(ev);
        }
    }

    void route_event(const SDL_Event& ev) {
        switch (ev.type) {
        case SDL_EVENT_QUIT:
            for (auto& [id, win] : windows) {
                (void)id;
                win->should_close = true;
            }
            return;
        case SDL_EVENT_GAMEPAD_ADDED:
            open_gamepad(ev.gdevice.which);
            return;
        case SDL_EVENT_GAMEPAD_REMOVED:
            close_gamepad(ev.gdevice.which);
            for (auto& [id, win] : windows) {
                (void)id;
                win->pending_events.push_back(ev);
            }
            return;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            for (auto& [id, win] : windows) {
                (void)id;
                win->pending_events.push_back(ev);
            }
            return;
        default:
            break;
        }

        SDL_WindowID target_id = 0;
        if (ev.type >= SDL_EVENT_WINDOW_FIRST && ev.type <= SDL_EVENT_WINDOW_LAST) {
            target_id = ev.window.windowID;
        } else if (ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_KEY_UP) {
            target_id = ev.key.windowID;
        } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN || ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
            target_id = ev.button.windowID;
        } else if (ev.type == SDL_EVENT_MOUSE_MOTION) {
            target_id = ev.motion.windowID;
        } else if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
            target_id = ev.wheel.windowID;
        }
        if (target_id == 0U) {
            return;
        }
        if (const auto it = windows.find(target_id); it != windows.end()) {
            it->second->pending_events.push_back(ev);
        }
    }
};

Window::Impl::~Impl() {
    if (platform && window_id != 0U) {
        platform->windows.erase(window_id);
    }
    if (sdl_window) {
        SDL_DestroyWindow(sdl_window);
    }
}

void Window::Impl::refresh_metrics() noexcept {
    if (!sdl_window) {
        return;
    }
    int w = 0;
    int h = 0;
    SDL_GetWindowSize(sdl_window, &w, &h);
    width = w > 0 ? static_cast<uint32_t>(w) : 0U;
    height = h > 0 ? static_cast<uint32_t>(h) : 0U;

    int pw = 0;
    int ph = 0;
    SDL_GetWindowSizeInPixels(sdl_window, &pw, &ph);
    drawable_width = pw > 0 ? static_cast<uint32_t>(pw) : width;
    drawable_height = ph > 0 ? static_cast<uint32_t>(ph) : height;

    const float scale = SDL_GetWindowDisplayScale(sdl_window);
    dpi_scale = scale > 0.0f ? scale : 1.0f;
    minimized = (SDL_GetWindowFlags(sdl_window) & SDL_WINDOW_MINIMIZED) != 0ULL;
}

void Window::Impl::apply_event(const SDL_Event& ev, InputState& input) {
    switch (ev.type) {
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        should_close = true;
        break;
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_MINIMIZED:
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
        refresh_metrics();
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        input.reset_hardware_keyboard_and_mouse();
        break;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        if (!ev.key.repeat) {
            input.on_key_event(translate_scancode(ev.key.scancode), ev.type == SDL_EVENT_KEY_DOWN);
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        input.on_mouse_button(translate_mouse_button(ev.button.button),
                              ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
        break;
    case SDL_EVENT_MOUSE_MOTION:
        input.on_mouse_move(ev.motion.x, ev.motion.y, ev.motion.xrel, ev.motion.yrel);
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        input.on_mouse_wheel(ev.wheel.x, ev.wheel.y);
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        input.reset_hardware_gamepad();
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        input.on_gamepad_button(translate_gamepad_button(ev.gbutton.button),
                                ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN);
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        input.on_gamepad_axis(translate_gamepad_axis(ev.gaxis.axis),
                              static_cast<float>(ev.gaxis.value) / 32767.0f);
        break;
    default:
        break;
    }
}

Platform::Platform(std::shared_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}
Platform::Platform(Platform&& other) noexcept = default;
Platform& Platform::operator=(Platform&& other) noexcept = default;
Platform::~Platform() = default;

core::Result<Platform> Platform::create(const PlatformDesc& desc) {
    auto impl = std::make_shared<Impl>();
    impl->headless = desc.headless;

    if (!desc.headless) {
        auto& st = sdl_state();
        std::scoped_lock lock(st.mutex);
        if (st.video_refs == 0U && !SDL_InitSubSystem(SDL_INIT_VIDEO)) {
            return core::Error::make(core::ErrorCode::DeviceError,
                                     std::string("SDL_InitSubSystem(VIDEO) failed: ") +
                                         SDL_GetError());
        }
        ++st.video_refs;
        impl->initialized_video = true;

        if (desc.enable_gamepad) {
            if (st.gamepad_refs == 0U && SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
                ++st.gamepad_refs;
                impl->initialized_gamepad = true;
            } else if (st.gamepad_refs > 0U) {
                ++st.gamepad_refs;
                impl->initialized_gamepad = true;
            }
        }
    }
    impl->open_connected_gamepads();
    return Platform(std::move(impl));
}

bool Platform::is_headless() const noexcept {
    return impl_ ? impl_->headless : true;
}

Window::Window(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}
Window::Window(Window&& other) noexcept = default;
Window& Window::operator=(Window&& other) noexcept = default;
Window::~Window() = default;

core::Result<Window> Window::create(Platform& platform, const WindowDesc& desc) {
    if (!platform.is_valid()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Platform is not initialized");
    }
    auto impl = std::make_unique<Impl>();
    impl->platform = platform.impl_;
    impl->width = desc.width;
    impl->height = desc.height;
    impl->drawable_width = desc.width;
    impl->drawable_height = desc.height;
    impl->vulkan_enabled = desc.vulkan_enabled;

    if (desc.mode == WindowMode::Headless || platform.is_headless()) {
        impl->headless = true;
        return Window(std::move(impl));
    }

    SDL_WindowFlags flags = SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (desc.resizable) {
        flags |= SDL_WINDOW_RESIZABLE;
    }
    if (desc.mode == WindowMode::BorderlessFullscreen) {
        flags |= SDL_WINDOW_FULLSCREEN;
    }
    if (desc.vulkan_enabled) {
        flags |= SDL_WINDOW_VULKAN;
    }

    impl->sdl_window = SDL_CreateWindow(desc.title.c_str(), static_cast<int>(desc.width),
                                        static_cast<int>(desc.height), flags);
    if (!impl->sdl_window) {
        return core::Error::make(core::ErrorCode::DeviceError,
                                 std::string("SDL_CreateWindow failed: ") + SDL_GetError());
    }
    impl->window_id = SDL_GetWindowID(impl->sdl_window);
    impl->platform->windows.emplace(impl->window_id, impl.get());
    impl->refresh_metrics();
    return Window(std::move(impl));
}

void Window::poll_events(InputState& input) {
    if (!impl_ || impl_->headless || !impl_->platform) {
        return;
    }
    impl_->platform->pump_sdl_events();
    while (!impl_->pending_events.empty()) {
        const SDL_Event ev = impl_->pending_events.front();
        impl_->pending_events.pop_front();
        impl_->apply_event(ev, input);
    }
}

void Window::request_close() noexcept {
    if (impl_) {
        impl_->should_close = true;
    }
}

void Window::set_title(std::string_view title) {
    if (impl_ && impl_->sdl_window) {
        const std::string copy(title);
        SDL_SetWindowTitle(impl_->sdl_window, copy.c_str());
    }
}

bool Window::should_close() const noexcept {
    return impl_ ? impl_->should_close : true;
}
bool Window::is_headless() const noexcept {
    return impl_ ? impl_->headless : true;
}
bool Window::is_minimized() const noexcept {
    return impl_ ? impl_->minimized : false;
}
uint32_t Window::width() const noexcept {
    return impl_ ? impl_->width : 0U;
}
uint32_t Window::height() const noexcept {
    return impl_ ? impl_->height : 0U;
}
uint32_t Window::drawable_width() const noexcept {
    return impl_ ? impl_->drawable_width : 0U;
}
uint32_t Window::drawable_height() const noexcept {
    return impl_ ? impl_->drawable_height : 0U;
}
float Window::dpi_scale() const noexcept {
    return impl_ ? impl_->dpi_scale : 1.0f;
}

std::vector<std::string> Window::required_vulkan_extensions() const {
    std::vector<std::string> exts;
    if (!impl_ || impl_->headless || !impl_->vulkan_enabled) {
        return exts;
    }
    Uint32 count = 0;
    const char* const* names = SDL_Vulkan_GetInstanceExtensions(&count);
    if (!names) {
        return exts;
    }
    exts.reserve(count);
    for (Uint32 i = 0; i < count; ++i) {
        exts.emplace_back(names[i]);
    }
    return exts;
}

core::Result<uint64_t> Window::create_vulkan_surface(void* vk_instance,
                                                     const void* vk_alloc_callbacks) const {
    if (!impl_ || impl_->headless || !impl_->sdl_window || !impl_->vulkan_enabled) {
        return core::Error::make(core::ErrorCode::Unsupported,
                                 "Cannot create Vulkan surface for headless or non-Vulkan window");
    }
    if (!vk_instance) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "vk_instance must not be null");
    }
    VkSurfaceKHR surface{};
    const bool ok = SDL_Vulkan_CreateSurface(
        impl_->sdl_window, reinterpret_cast<VkInstance>(vk_instance),
        reinterpret_cast<const VkAllocationCallbacks*>(vk_alloc_callbacks), &surface);
    if (!ok) {
        return core::Error::make(core::ErrorCode::DeviceError,
                                 std::string("SDL_Vulkan_CreateSurface failed: ") + SDL_GetError());
    }
    return pack_vk_handle(surface);
}

} // namespace astral::platform
