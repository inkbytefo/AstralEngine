#pragma once

#include "astral/core/math.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace astral::platform {

// Transparent C++20 string hash enabling zero-allocation std::string_view lookups.
struct TransparentStringHash {
    using is_transparent = void;
    [[nodiscard]] size_t operator()(std::string_view sv) const noexcept {
        return std::hash<std::string_view>{}(sv);
    }
    [[nodiscard]] size_t operator()(const std::string& s) const noexcept {
        return std::hash<std::string_view>{}(s);
    }
};

template <typename V>
using ActionTable = std::unordered_map<std::string, V, TransparentStringHash, std::equal_to<>>;

enum class KeyCode : uint16_t {
    Unknown = 0,
    A,
    B,
    C,
    D,
    E,
    F,
    G,
    H,
    I,
    J,
    K,
    L,
    M,
    N,
    O,
    P,
    Q,
    R,
    S,
    T,
    U,
    V,
    W,
    X,
    Y,
    Z,
    Num0,
    Num1,
    Num2,
    Num3,
    Num4,
    Num5,
    Num6,
    Num7,
    Num8,
    Num9,
    Space,
    Enter,
    Escape,
    Tab,
    Backspace,
    LeftShift,
    RightShift,
    LeftCtrl,
    RightCtrl,
    LeftAlt,
    RightAlt,
    Up,
    Down,
    Left,
    Right,
    F1,
    F2,
    F3,
    F4,
    F5,
    F6,
    F7,
    F8,
    F9,
    F10,
    F11,
    F12,
    Count,
};

enum class MouseButton : uint8_t {
    Left = 0,
    Middle,
    Right,
    X1,
    X2,
    Count,
};

enum class GamepadButton : uint8_t {
    South = 0,
    East,
    West,
    North,
    LeftShoulder,
    RightShoulder,
    Start,
    Back,
    DPadUp,
    DPadDown,
    DPadLeft,
    DPadRight,
    Count,
};

enum class GamepadAxis : uint8_t {
    LeftX = 0,
    LeftY,
    RightX,
    RightY,
    LeftTrigger,
    RightTrigger,
    Count,
};

enum class BindingKind : uint8_t {
    Key = 0,
    MouseButton,
    GamepadButton,
    GamepadAxis,
};

struct InputBinding {
    BindingKind kind = BindingKind::Key;
    uint16_t code = 0;
    float scale = 1.0f;
    float deadzone = 0.15f;

    [[nodiscard]] static constexpr InputBinding key(KeyCode k, float s = 1.0f) noexcept {
        return {BindingKind::Key, static_cast<uint16_t>(k), s, 0.0f};
    }
    [[nodiscard]] static constexpr InputBinding mouse(MouseButton b, float s = 1.0f) noexcept {
        return {BindingKind::MouseButton, static_cast<uint16_t>(b), s, 0.0f};
    }
    [[nodiscard]] static constexpr InputBinding gamepad(GamepadButton b, float s = 1.0f) noexcept {
        return {BindingKind::GamepadButton, static_cast<uint16_t>(b), s, 0.0f};
    }
    [[nodiscard]] static constexpr InputBinding axis(GamepadAxis a, float s = 1.0f,
                                                     float dz = 0.15f) noexcept {
        return {BindingKind::GamepadAxis, static_cast<uint16_t>(a), s, dz};
    }
};

struct ActionConfig {
    std::vector<InputBinding> bindings;
    float buffer_window_sec = 0.10f;
};

class InputMap {
public:
    void bind(std::string_view action, InputBinding binding);
    void set_buffer_window(std::string_view action, float seconds);
    void clear_action(std::string_view action);
    [[nodiscard]] const ActionConfig* find(std::string_view action) const noexcept;
    [[nodiscard]] const ActionTable<ActionConfig>& actions() const noexcept { return actions_; }

private:
    ActionTable<ActionConfig> actions_;
};

class InputState {
public:
    static constexpr size_t kKeyCount = static_cast<size_t>(KeyCode::Count);
    static constexpr size_t kMouseCount = static_cast<size_t>(MouseButton::Count);
    static constexpr size_t kPadBtnCount = static_cast<size_t>(GamepadButton::Count);
    static constexpr size_t kPadAxisCount = static_cast<size_t>(GamepadAxis::Count);

    void begin_frame();
    void update_actions(double now_sec, const InputMap& map);

    // Hardware feed (stored separately from synthetic state; ignored in exclusive synthetic mode).
    void on_key_event(KeyCode key, bool pressed);
    void on_mouse_button(MouseButton btn, bool pressed);
    void on_mouse_move(float x, float y, float dx, float dy);
    void on_mouse_wheel(float dx, float dy);
    void on_gamepad_button(GamepadButton btn, bool pressed);
    void on_gamepad_axis(GamepadAxis axis, float value);
    void reset_hardware_keyboard_and_mouse() noexcept;
    void reset_hardware_gamepad() noexcept;

    // Deterministic synthetic input (isolated from hardware state).
    void set_exclusive_synthetic_input(bool exclusive) noexcept {
        exclusive_synthetic_ = exclusive;
    }
    [[nodiscard]] bool is_exclusive_synthetic_input() const noexcept {
        return exclusive_synthetic_;
    }
    void inject_key(KeyCode key, bool pressed);
    void inject_axis(GamepadAxis axis, float value);
    void inject_action(std::string_view action, float value, bool pressed);
    void clear_synthetic();

    // Raw state queries (effective = synthetic when exclusive, else hardware | synthetic).
    [[nodiscard]] bool is_key_down(KeyCode key) const noexcept;
    [[nodiscard]] bool is_key_just_pressed(KeyCode key) const noexcept;
    [[nodiscard]] bool is_key_just_released(KeyCode key) const noexcept;
    [[nodiscard]] bool is_mouse_down(MouseButton btn) const noexcept;
    [[nodiscard]] math::Vec2 mouse_position() const noexcept { return mouse_pos_; }
    [[nodiscard]] math::Vec2 mouse_delta() const noexcept { return mouse_delta_; }
    [[nodiscard]] math::Vec2 mouse_wheel() const noexcept { return mouse_wheel_; }

    // Action queries (zero-allocation transparent lookups, genuinely noexcept).
    [[nodiscard]] float action_value(std::string_view action, const InputMap& map) const noexcept;
    [[nodiscard]] bool is_action_down(std::string_view action, const InputMap& map) const noexcept;
    [[nodiscard]] bool is_action_just_pressed(std::string_view action) const noexcept;
    [[nodiscard]] bool is_action_just_released(std::string_view action) const noexcept;
    [[nodiscard]] bool is_action_buffered(std::string_view action, double now_sec) const noexcept;
    bool consume_buffered_action(std::string_view action, double now_sec) noexcept;

private:
    struct SyntheticAction {
        float value = 0.0f;
        bool pressed = false;
    };

    struct ActionRuntime {
        bool down = false;
        bool prev_down = false;
        double buffered_until_sec = -1.0;
    };

    [[nodiscard]] bool effective_pad_button(size_t idx) const noexcept;
    [[nodiscard]] float effective_pad_axis(size_t idx) const noexcept;
    void update_action_edges(double now_sec, const InputMap& map);

    std::array<bool, kKeyCount> hw_keys_down_{};
    std::array<bool, kKeyCount> syn_keys_down_{};
    std::array<bool, kKeyCount> keys_prev_{};
    std::array<bool, kMouseCount> hw_mouse_down_{};
    std::array<bool, kPadBtnCount> hw_pad_buttons_{};
    std::array<float, kPadAxisCount> hw_pad_axes_{};
    std::array<float, kPadAxisCount> syn_pad_axes_{};
    math::Vec2 mouse_pos_{};
    math::Vec2 mouse_delta_{};
    math::Vec2 mouse_wheel_{};
    bool exclusive_synthetic_ = false;
    ActionTable<SyntheticAction> synthetic_actions_;
    ActionTable<ActionRuntime> action_runtime_;
};

[[nodiscard]] float apply_deadzone(float raw, float deadzone) noexcept;
[[nodiscard]] math::Vec2 apply_radial_deadzone(math::Vec2 raw, float deadzone) noexcept;

} // namespace astral::platform
