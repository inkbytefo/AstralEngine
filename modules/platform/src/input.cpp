#include "astral/platform/input.hpp"

#include <algorithm>
#include <cmath>

namespace astral::platform {

float apply_deadzone(float raw, float deadzone) noexcept {
    if (!std::isfinite(raw) || !std::isfinite(deadzone)) {
        return 0.0f;
    }
    const float dz = std::clamp(deadzone, 0.0f, 0.99f);
    const float clamped = std::clamp(raw, -1.0f, 1.0f);
    const float mag = std::fabs(clamped);
    if (mag <= dz) {
        return 0.0f;
    }
    const float rescaled = (mag - dz) / (1.0f - dz);
    return clamped < 0.0f ? -rescaled : rescaled;
}

math::Vec2 apply_radial_deadzone(math::Vec2 raw, float deadzone) noexcept {
    if (!std::isfinite(raw.x) || !std::isfinite(raw.y) || !std::isfinite(deadzone)) {
        return {};
    }
    const float dz = std::clamp(deadzone, 0.0f, 0.99f);
    const float mag = math::length(raw);
    if (mag <= dz) {
        return {};
    }
    const float clamped_mag = std::min(mag, 1.0f);
    const float rescaled = (clamped_mag - dz) / (1.0f - dz);
    return (raw / mag) * rescaled;
}

void InputMap::bind(std::string_view action, InputBinding binding) {
    actions_[std::string(action)].bindings.push_back(binding);
}

void InputMap::set_buffer_window(std::string_view action, float seconds) {
    actions_[std::string(action)].buffer_window_sec =
        std::isfinite(seconds) ? std::max(0.0f, seconds) : 0.0f;
}

void InputMap::clear_action(std::string_view action) {
    if (const auto it = actions_.find(action); it != actions_.end()) {
        actions_.erase(it);
    }
}

const ActionConfig* InputMap::find(std::string_view action) const noexcept {
    const auto it = actions_.find(action);
    return it != actions_.end() ? &it->second : nullptr;
}

void InputState::begin_frame() {
    for (size_t i = 0; i < kKeyCount; ++i) {
        keys_prev_[i] =
            exclusive_synthetic_ ? syn_keys_down_[i] : (hw_keys_down_[i] || syn_keys_down_[i]);
    }
    mouse_delta_ = {};
    mouse_wheel_ = {};
}

void InputState::update_actions(double now_sec, const InputMap& map) {
    update_action_edges(now_sec, map);
}

void InputState::on_key_event(KeyCode key, bool pressed) {
    if (exclusive_synthetic_) {
        return;
    }
    const auto idx = static_cast<size_t>(key);
    if (idx < kKeyCount) {
        hw_keys_down_[idx] = pressed;
    }
}

void InputState::on_mouse_button(MouseButton btn, bool pressed) {
    if (exclusive_synthetic_) {
        return;
    }
    const auto idx = static_cast<size_t>(btn);
    if (idx < kMouseCount) {
        hw_mouse_down_[idx] = pressed;
    }
}

void InputState::on_mouse_move(float x, float y, float dx, float dy) {
    if (exclusive_synthetic_) {
        return;
    }
    mouse_pos_ = {x, y};
    mouse_delta_.x += dx;
    mouse_delta_.y += dy;
}

void InputState::on_mouse_wheel(float dx, float dy) {
    if (exclusive_synthetic_) {
        return;
    }
    mouse_wheel_.x += dx;
    mouse_wheel_.y += dy;
}

void InputState::on_gamepad_button(GamepadButton btn, bool pressed) {
    if (exclusive_synthetic_) {
        return;
    }
    const auto idx = static_cast<size_t>(btn);
    if (idx < kPadBtnCount) {
        hw_pad_buttons_[idx] = pressed;
    }
}

void InputState::on_gamepad_axis(GamepadAxis axis, float value) {
    if (exclusive_synthetic_) {
        return;
    }
    const auto idx = static_cast<size_t>(axis);
    if (idx < kPadAxisCount) {
        hw_pad_axes_[idx] = std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) : 0.0f;
    }
}

void InputState::reset_hardware_keyboard_and_mouse() noexcept {
    hw_keys_down_.fill(false);
    hw_mouse_down_.fill(false);
}

void InputState::reset_hardware_gamepad() noexcept {
    hw_pad_buttons_.fill(false);
    hw_pad_axes_.fill(0.0f);
}

void InputState::inject_key(KeyCode key, bool pressed) {
    const auto idx = static_cast<size_t>(key);
    if (idx < kKeyCount) {
        syn_keys_down_[idx] = pressed;
    }
}

void InputState::inject_axis(GamepadAxis axis, float value) {
    const auto idx = static_cast<size_t>(axis);
    if (idx < kPadAxisCount) {
        syn_pad_axes_[idx] = std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) : 0.0f;
    }
}

void InputState::inject_action(std::string_view action, float value, bool pressed) {
    const float safe_val = std::isfinite(value) ? value : 0.0f;
    synthetic_actions_[std::string(action)] = SyntheticAction{safe_val, pressed};
}

void InputState::clear_synthetic() {
    synthetic_actions_.clear();
    syn_keys_down_.fill(false);
    syn_pad_axes_.fill(0.0f);
}

bool InputState::is_key_down(KeyCode key) const noexcept {
    const auto idx = static_cast<size_t>(key);
    if (idx >= kKeyCount) {
        return false;
    }
    return exclusive_synthetic_ ? syn_keys_down_[idx] : (hw_keys_down_[idx] || syn_keys_down_[idx]);
}

bool InputState::is_key_just_pressed(KeyCode key) const noexcept {
    const auto idx = static_cast<size_t>(key);
    return idx < kKeyCount ? (is_key_down(key) && !keys_prev_[idx]) : false;
}

bool InputState::is_key_just_released(KeyCode key) const noexcept {
    const auto idx = static_cast<size_t>(key);
    return idx < kKeyCount ? (!is_key_down(key) && keys_prev_[idx]) : false;
}

bool InputState::is_mouse_down(MouseButton btn) const noexcept {
    const auto idx = static_cast<size_t>(btn);
    if (exclusive_synthetic_ || idx >= kMouseCount) {
        return false;
    }
    return hw_mouse_down_[idx];
}

bool InputState::effective_pad_button(size_t idx) const noexcept {
    return (!exclusive_synthetic_ && idx < kPadBtnCount) ? hw_pad_buttons_[idx] : false;
}

float InputState::effective_pad_axis(size_t idx) const noexcept {
    if (idx >= kPadAxisCount) {
        return 0.0f;
    }
    if (exclusive_synthetic_) {
        return syn_pad_axes_[idx];
    }
    return std::fabs(syn_pad_axes_[idx]) > std::fabs(hw_pad_axes_[idx]) ? syn_pad_axes_[idx]
                                                                        : hw_pad_axes_[idx];
}

float InputState::action_value(std::string_view action, const InputMap& map) const noexcept {
    const auto syn_it = synthetic_actions_.find(action);
    if (syn_it != synthetic_actions_.end()) {
        return syn_it->second.value;
    }
    const ActionConfig* cfg = map.find(action);
    if (!cfg) {
        return 0.0f;
    }
    float max_pos = 0.0f;
    float min_neg = 0.0f;
    for (const InputBinding& b : cfg->bindings) {
        float val = 0.0f;
        switch (b.kind) {
        case BindingKind::Key:
            val = is_key_down(static_cast<KeyCode>(b.code)) ? b.scale : 0.0f;
            break;
        case BindingKind::MouseButton:
            val = is_mouse_down(static_cast<MouseButton>(b.code)) ? b.scale : 0.0f;
            break;
        case BindingKind::GamepadButton:
            val = effective_pad_button(b.code) ? b.scale : 0.0f;
            break;
        case BindingKind::GamepadAxis:
            val = apply_deadzone(effective_pad_axis(b.code), b.deadzone) * b.scale;
            break;
        }
        if (val > max_pos) {
            max_pos = val;
        } else if (val < min_neg) {
            min_neg = val;
        }
    }
    return max_pos + min_neg;
}

bool InputState::is_action_down(std::string_view action, const InputMap& map) const noexcept {
    const auto syn_it = synthetic_actions_.find(action);
    if (syn_it != synthetic_actions_.end()) {
        return syn_it->second.pressed || std::fabs(syn_it->second.value) > 0.5f;
    }
    return std::fabs(action_value(action, map)) > 0.5f;
}

void InputState::update_action_edges(double now_sec, const InputMap& map) {
    auto update_one = [this, now_sec](const std::string& name, bool now_down, float buffer_sec) {
        ActionRuntime& rt = action_runtime_[name];
        rt.prev_down = rt.down;
        rt.down = now_down;
        if (rt.down && !rt.prev_down && buffer_sec > 0.0f) {
            rt.buffered_until_sec = now_sec + static_cast<double>(buffer_sec);
        }
    };

    for (const auto& [name, cfg] : map.actions()) {
        update_one(name, is_action_down(name, map), cfg.buffer_window_sec);
    }
    for (const auto& [name, syn] : synthetic_actions_) {
        if (map.find(name) == nullptr) {
            update_one(name, syn.pressed || std::fabs(syn.value) > 0.5f, 0.10f);
        }
    }
    // Advance and prune runtime entries that were removed from map & synthetic overrides.
    for (auto it = action_runtime_.begin(); it != action_runtime_.end();) {
        const bool active_key = (map.find(it->first) != nullptr) ||
                                (synthetic_actions_.find(it->first) != synthetic_actions_.end());
        if (!active_key) {
            it->second.prev_down = it->second.down;
            it->second.down = false;
            if (!it->second.down && !it->second.prev_down &&
                now_sec > it->second.buffered_until_sec) {
                it = action_runtime_.erase(it);
                continue;
            }
        }
        ++it;
    }
}

bool InputState::is_action_just_pressed(std::string_view action) const noexcept {
    const auto it = action_runtime_.find(action);
    return it != action_runtime_.end() ? (it->second.down && !it->second.prev_down) : false;
}

bool InputState::is_action_just_released(std::string_view action) const noexcept {
    const auto it = action_runtime_.find(action);
    return it != action_runtime_.end() ? (!it->second.down && it->second.prev_down) : false;
}

bool InputState::is_action_buffered(std::string_view action, double now_sec) const noexcept {
    const auto it = action_runtime_.find(action);
    return it != action_runtime_.end() ? (now_sec <= it->second.buffered_until_sec) : false;
}

bool InputState::consume_buffered_action(std::string_view action, double now_sec) noexcept {
    const auto it = action_runtime_.find(action);
    if (it != action_runtime_.end() && now_sec <= it->second.buffered_until_sec) {
        it->second.buffered_until_sec = -1.0;
        return true;
    }
    return false;
}

} // namespace astral::platform
