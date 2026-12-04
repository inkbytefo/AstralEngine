#include "editor_internal.hpp"

#include <algorithm>

namespace astral::editor::detail {

namespace {

[[nodiscard]] ImGuiKey to_imgui_key(platform::KeyCode key) noexcept {
    static constexpr ImGuiKey kKeyTable[platform::InputState::kKeyCount] = {
        ImGuiKey_None,     ImGuiKey_A,         ImGuiKey_B,         ImGuiKey_C,
        ImGuiKey_D,        ImGuiKey_E,         ImGuiKey_F,         ImGuiKey_G,
        ImGuiKey_H,        ImGuiKey_I,         ImGuiKey_J,         ImGuiKey_K,
        ImGuiKey_L,        ImGuiKey_M,         ImGuiKey_N,         ImGuiKey_O,
        ImGuiKey_P,        ImGuiKey_Q,         ImGuiKey_R,         ImGuiKey_S,
        ImGuiKey_T,        ImGuiKey_U,         ImGuiKey_V,         ImGuiKey_W,
        ImGuiKey_X,        ImGuiKey_Y,         ImGuiKey_Z,         ImGuiKey_0,
        ImGuiKey_1,        ImGuiKey_2,         ImGuiKey_3,         ImGuiKey_4,
        ImGuiKey_5,        ImGuiKey_6,         ImGuiKey_7,         ImGuiKey_8,
        ImGuiKey_9,        ImGuiKey_Space,     ImGuiKey_Enter,     ImGuiKey_Escape,
        ImGuiKey_Tab,      ImGuiKey_Backspace, ImGuiKey_LeftShift, ImGuiKey_RightShift,
        ImGuiKey_LeftCtrl, ImGuiKey_RightCtrl, ImGuiKey_LeftAlt,   ImGuiKey_RightAlt,
        ImGuiKey_UpArrow,  ImGuiKey_DownArrow, ImGuiKey_LeftArrow, ImGuiKey_RightArrow,
        ImGuiKey_F1,       ImGuiKey_F2,        ImGuiKey_F3,        ImGuiKey_F4,
        ImGuiKey_F5,       ImGuiKey_F6,        ImGuiKey_F7,        ImGuiKey_F8,
        ImGuiKey_F9,       ImGuiKey_F10,       ImGuiKey_F11,       ImGuiKey_F12,
    };
    const auto idx = static_cast<size_t>(key);
    return idx < platform::InputState::kKeyCount ? kKeyTable[idx] : ImGuiKey_None;
}

[[nodiscard]] int to_imgui_mouse_button(platform::MouseButton btn) noexcept {
    static constexpr int kMouseTable[platform::InputState::kMouseCount] = {
        ImGuiMouseButton_Left, ImGuiMouseButton_Middle, ImGuiMouseButton_Right, 3, 4,
    };
    const auto idx = static_cast<size_t>(btn);
    return idx < platform::InputState::kMouseCount ? kMouseTable[idx] : -1;
}

} // namespace

void ImGuiInputBridge::feed(const platform::InputState& input, double dt, uint32_t width,
                            uint32_t height, bool has_window) {
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize =
        ImVec2(static_cast<float>(std::max(width, 1U)), static_cast<float>(std::max(height, 1U)));
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    io.DeltaTime = static_cast<float>(dt > 1e-6 ? dt : (1.0 / 60.0));
    io.BackendPlatformName = has_window ? "astral_platform_window" : "astral_platform_headless";

    const math::Vec2 pos = input.mouse_position();
    io.AddMousePosEvent(pos.x, pos.y);
    const math::Vec2 wheel = input.mouse_wheel();
    if (wheel.x != 0.0f || wheel.y != 0.0f) {
        io.AddMouseWheelEvent(wheel.x, wheel.y);
    }

    for (size_t i = 0U; i < platform::InputState::kMouseCount; ++i) {
        const auto btn = static_cast<platform::MouseButton>(i);
        const bool down = input.is_mouse_down(btn);
        if (down != prev_mouse_[i]) {
            const int im_btn = to_imgui_mouse_button(btn);
            if (im_btn >= 0) {
                io.AddMouseButtonEvent(im_btn, down);
            }
            prev_mouse_[i] = down;
        }
    }

    const bool ctrl = input.is_key_down(platform::KeyCode::LeftCtrl) ||
                      input.is_key_down(platform::KeyCode::RightCtrl);
    const bool shift = input.is_key_down(platform::KeyCode::LeftShift) ||
                       input.is_key_down(platform::KeyCode::RightShift);
    const bool alt = input.is_key_down(platform::KeyCode::LeftAlt) ||
                     input.is_key_down(platform::KeyCode::RightAlt);
    io.AddKeyEvent(ImGuiMod_Ctrl, ctrl);
    io.AddKeyEvent(ImGuiMod_Shift, shift);
    io.AddKeyEvent(ImGuiMod_Alt, alt);

    for (size_t i = 1U; i < platform::InputState::kKeyCount; ++i) {
        const auto kc = static_cast<platform::KeyCode>(i);
        const bool down = input.is_key_down(kc);
        if (down != prev_keys_[i]) {
            const ImGuiKey ik = to_imgui_key(kc);
            if (ik != ImGuiKey_None) {
                io.AddKeyEvent(ik, down);
            }
            prev_keys_[i] = down;
        }
    }
}

} // namespace astral::editor::detail
