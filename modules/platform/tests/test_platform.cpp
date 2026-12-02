#include "astral/platform/input.hpp"
#include "astral/platform/paths.hpp"
#include "astral/platform/window.hpp"

#include "astral_test.hpp"

#include <limits>
#include <utility>

ASTRAL_TEST(platform_input_actions_deadzone_cancellation_and_buffering) {
    using namespace astral::platform;

    ASTRAL_CHECK_NEAR(apply_deadzone(0.10f, 0.15f), 0.0f, 1.0e-5f);
    ASTRAL_CHECK_NEAR(apply_deadzone(1.0f, 0.20f), 1.0f, 1.0e-5f);
    ASTRAL_CHECK_NEAR(apply_deadzone(1.8f, 0.20f), 1.0f, 1.0e-5f);
    ASTRAL_CHECK_NEAR(apply_deadzone(-0.60f, 0.20f), -0.5f, 1.0e-5f);
    ASTRAL_CHECK_NEAR(apply_deadzone(std::numeric_limits<float>::quiet_NaN(), 0.15f), 0.0f,
                      1.0e-5f);

    const auto stick = apply_radial_deadzone({0.1f, 0.05f}, 0.2f);
    ASTRAL_CHECK_NEAR(stick.x, 0.0f, 1.0e-5f);
    ASTRAL_CHECK_NEAR(stick.y, 0.0f, 1.0e-5f);

    InputMap map;
    map.bind("pinball_flipper_left_action", InputBinding::key(KeyCode::LeftShift));
    map.bind("pinball_flipper_left_action", InputBinding::gamepad(GamepadButton::LeftShoulder));
    map.set_buffer_window("pinball_flipper_left_action", 0.10f);
    map.bind("move_x", InputBinding::key(KeyCode::A, -1.0f));
    map.bind("move_x", InputBinding::key(KeyCode::D, 1.0f));
    map.bind("plunger", InputBinding::axis(GamepadAxis::RightTrigger, 1.0f, 0.10f));

    InputState input;
    input.begin_frame();
    input.on_key_event(KeyCode::LeftShift, true);
    input.on_key_event(KeyCode::A, true);
    input.on_key_event(KeyCode::D, true);
    input.update_actions(1.00, map);

    ASTRAL_CHECK(input.is_key_down(KeyCode::LeftShift));
    ASTRAL_CHECK(input.is_key_just_pressed(KeyCode::LeftShift));
    ASTRAL_CHECK(input.is_action_down("pinball_flipper_left_action", map));
    ASTRAL_CHECK(input.is_action_just_pressed("pinball_flipper_left_action"));
    ASTRAL_CHECK(input.is_action_buffered("pinball_flipper_left_action", 1.05));
    // Opposing A (-1) + D (+1) must cancel to 0!
    ASTRAL_CHECK_NEAR(input.action_value("move_x", map), 0.0f, 1.0e-5f);

    // Release on next frame: just_released true, buffered press still valid within 100ms, expires
    // after.
    input.begin_frame();
    input.on_key_event(KeyCode::LeftShift, false);
    input.update_actions(1.06, map);
    ASTRAL_CHECK(input.is_action_just_released("pinball_flipper_left_action"));
    ASTRAL_CHECK(input.is_action_buffered("pinball_flipper_left_action", 1.06));
    ASTRAL_CHECK(!input.is_action_buffered("pinball_flipper_left_action", 1.15));
    ASTRAL_CHECK(input.consume_buffered_action("pinball_flipper_left_action", 1.06));
    ASTRAL_CHECK(!input.is_action_buffered("pinball_flipper_left_action", 1.06));

    // NaN axis must be clamped cleanly to 0.
    input.begin_frame();
    input.on_gamepad_axis(GamepadAxis::RightTrigger, std::numeric_limits<float>::quiet_NaN());
    input.update_actions(1.20, map);
    ASTRAL_CHECK_NEAR(input.action_value("plunger", map), 0.0f, 1.0e-5f);
}

ASTRAL_TEST(platform_synthetic_isolation_and_stale_edge_cleanup) {
    using namespace astral::platform;

    InputMap map;
    map.bind("launch", InputBinding::key(KeyCode::Space));

    InputState input;
    // Hold hardware Space, then enable exclusive synthetic mode: Space must NOT be stuck down!
    input.begin_frame();
    input.on_key_event(KeyCode::Space, true);
    input.update_actions(0.1, map);
    ASTRAL_CHECK(input.is_key_down(KeyCode::Space));

    input.set_exclusive_synthetic_input(true);
    input.begin_frame();
    input.update_actions(0.2, map);
    ASTRAL_CHECK(!input.is_key_down(KeyCode::Space));
    ASTRAL_CHECK(!input.is_action_down("launch", map));

    // Unmapped synthetic action must NOT stay just_pressed forever after clear_synthetic()!
    input.begin_frame();
    input.inject_action("agent_nudge", 1.0f, true);
    input.update_actions(0.3, map);
    ASTRAL_CHECK(input.is_action_just_pressed("agent_nudge"));

    input.clear_synthetic();
    input.begin_frame();
    input.update_actions(0.35, map);
    ASTRAL_CHECK(!input.is_action_just_pressed("agent_nudge"));
    ASTRAL_CHECK(input.is_action_just_released("agent_nudge"));

    input.begin_frame();
    input.update_actions(0.50, map);
    ASTRAL_CHECK(!input.is_action_just_pressed("agent_nudge"));
    ASTRAL_CHECK(!input.is_action_just_released("agent_nudge"));

    // Returning to non-exclusive mode preserves hardware state after clear_synthetic().
    input.set_exclusive_synthetic_input(false);
    input.inject_key(KeyCode::Z, true);
    input.clear_synthetic();
    ASTRAL_CHECK(input.is_key_down(KeyCode::Space));
    ASTRAL_CHECK(!input.is_key_down(KeyCode::Z));

    // Clearing a mapped action advances its runtime edge cleanly.
    map.clear_action("launch");
    input.begin_frame();
    input.update_actions(0.60, map);
    ASTRAL_CHECK(!input.is_action_just_pressed("launch"));
}

ASTRAL_TEST(platform_headless_window_lifetime_moves_and_paths) {
    using namespace astral::platform;

    auto plat = Platform::create(PlatformDesc{.headless = true});
    ASTRAL_REQUIRE(plat.ok());
    Platform moved_plat = std::move(plat.value());
    ASTRAL_CHECK(moved_plat.is_valid());
    ASTRAL_CHECK(moved_plat.is_headless());

    auto win_res = Window::create(moved_plat, WindowDesc{.title = "HeadlessCI",
                                                         .width = 800U,
                                                         .height = 600U,
                                                         .mode = WindowMode::Headless});
    ASTRAL_REQUIRE(win_res.ok());
    Window win = std::move(win_res.value());
    ASTRAL_CHECK(win.is_headless());
    ASTRAL_CHECK(win.width() == 800U);
    ASTRAL_CHECK(win.height() == 600U);
    ASTRAL_CHECK(!win.should_close());
    ASTRAL_CHECK(win.required_vulkan_extensions().empty());
    ASTRAL_CHECK(!win.create_vulkan_surface(nullptr).ok());

    InputState input;
    win.poll_events(input);
    win.request_close();
    ASTRAL_CHECK(win.should_close());

    ASTRAL_CHECK(!executable_dir().empty());
    ASTRAL_CHECK(!temp_dir().empty());
    ASTRAL_CHECK(!user_data_dir("AstralEngine", "PlatformTests").empty());
}

ASTRAL_TEST_MAIN()
