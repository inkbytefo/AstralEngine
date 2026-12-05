#include "pinball_game.hpp"

#include "astral/core/visitor.hpp"
#include "astral/world/components.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#ifndef PINBALL_ASSETS_DIR
#define PINBALL_ASSETS_DIR ""
#endif

namespace astral::pinball {

namespace {

void read_string_array(const core::JsonValue& obj, const char* key, std::vector<std::string>& out) {
    const auto* arr_v = obj.find(key);
    if (!arr_v || !arr_v->is_array()) {
        return;
    }
    if (const auto* arr = arr_v->as_array()) {
        for (const auto& item : *arr) {
            if (item.is_string()) {
                out.emplace_back(item.as_string());
            }
        }
    }
}

[[nodiscard]] core::Result<std::string> read_vfs_text(const assets::Vfs& vfs,
                                                      std::string_view vpath) {
    auto bytes = vfs.read_bytes(vpath);
    if (!bytes) {
        return bytes.error();
    }
    return std::string(reinterpret_cast<const char*>(bytes.value().data()), bytes.value().size());
}

[[nodiscard]] core::Result<void> load_feature_from_vfs(const assets::Vfs& vfs,
                                                       script::ScriptEngine& se,
                                                       std::string_view feature_dir) {
    const std::string manifest_vpath = std::string(feature_dir) + "/feature.json";
    auto json_text = read_vfs_text(vfs, manifest_vpath);
    if (!json_text) {
        return json_text.error();
    }
    auto parsed = core::parse_json(json_text.value());
    if (!parsed || !parsed.value().is_object()) {
        return core::Error::make(core::ErrorCode::ParseError,
                                 "Invalid feature.json: " + manifest_vpath);
    }
    const auto& obj = parsed.value();
    const auto* name_v = obj.find("name");
    if (!name_v || !name_v->is_string() || name_v->as_string().empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Missing feature 'name' in " + manifest_vpath);
    }
    script::FeatureManifest manifest{};
    manifest.name = std::string(name_v->as_string());
    read_string_array(obj, "owned_components", manifest.owned_components);
    read_string_array(obj, "emitted_events", manifest.emitted_events);
    read_string_array(obj, "consumed_events", manifest.consumed_events);
    read_string_array(obj, "script_files", manifest.script_files);

    std::vector<std::pair<std::string, std::string>> sources;
    sources.reserve(manifest.script_files.size());
    for (const std::string& rel : manifest.script_files) {
        const std::string spath = std::string(feature_dir) + "/" + rel;
        auto src = read_vfs_text(vfs, spath);
        if (!src) {
            return src.error();
        }
        const std::filesystem::path stem = std::filesystem::path(rel).stem();
        sources.emplace_back(stem.string(), std::move(src.value()));
    }
    return se.load_feature(manifest, sources);
}

[[nodiscard]] double eval_number(script::ScriptEngine& se, std::string_view expr,
                                 double fallback = 0.0) {
    auto r = se.eval(expr);
    if (r.ok() && std::holds_alternative<double>(r.value())) {
        return std::get<double>(r.value());
    }
    return fallback;
}

[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] std::string resolve_archive_path(std::string_view filename,
                                               const std::string& exe_dir) {
    std::error_code ec;
    const std::filesystem::path rel(filename);
    if (!exe_dir.empty()) {
        const std::filesystem::path next_to_exe =
            std::filesystem::path(std::u8string_view(
                reinterpret_cast<const char8_t*>(exe_dir.data()), exe_dir.size())) /
            rel;
        if (std::filesystem::is_regular_file(next_to_exe, ec)) {
            return path_to_utf8(next_to_exe);
        }
    }
    if (std::filesystem::is_regular_file(rel, ec)) {
        return path_to_utf8(rel);
    }
    return {};
}

} // namespace

void PinballGame::fail(app::EngineServices& services, const std::string& msg) {
    failed_ = true;
    services.logger().error("pinball", msg);
    services.request_quit();
}

bool PinballGame::mount_game_vfs() {
    vfs_.clear_mounts();
    loaded_from_apak_ = false;
    has_engine_apak_ = false;
    cooked_shader_loads_ = 0U;

    const std::string eng_path = resolve_archive_path("engine.apak", exe_dir_);
    if (!eng_path.empty()) {
        if (auto r = vfs_.mount_apak("engine", eng_path, 0); r.ok()) {
            has_engine_apak_ = true;
        }
    }
    const std::string game_path = resolve_archive_path("game.apak", exe_dir_);
    if (!game_path.empty()) {
        if (auto r = vfs_.mount_apak("", game_path, 10); r.ok()) {
            loaded_from_apak_ = true;
        }
    }
    std::error_code ec;
    const std::string dev_dir(PINBALL_ASSETS_DIR);
    if (!loaded_from_apak_ && !has_engine_apak_ && !dev_dir.empty() &&
        std::filesystem::is_directory(dev_dir, ec)) {
        (void)vfs_.mount_disk("", dev_dir, 1);
    }
    return vfs_.exists("features/pinball_scoring/feature.json");
}

render::ShaderBytecodeLoader PinballGame::make_cooked_shader_loader() {
    return [this](std::string_view file, std::string_view entry,
                  shader::ShaderStage) -> core::Result<std::vector<uint32_t>> {
        const std::string vpath = "engine/" + std::string(file) + "." + std::string(entry) + ".spv";
        auto bytes = vfs_.read_bytes(vpath);
        if (!bytes) {
            return core::Error::make(core::ErrorCode::NotFound,
                                     "Missing cooked shader in engine.apak: " + vpath);
        }
        const auto& raw = bytes.value();
        if (raw.size() < 20U || (raw.size() % sizeof(uint32_t)) != 0U) {
            return core::Error::make(core::ErrorCode::ValidationFailed,
                                     "Corrupt cooked SPIR-V entry in engine.apak: " + vpath);
        }
        std::vector<uint32_t> words(raw.size() / sizeof(uint32_t));
        std::memcpy(words.data(), raw.data(), raw.size());
        ++cooked_shader_loads_;
        return words;
    };
}

core::Result<void> PinballGame::load_feature_sets(script::ScriptEngine& se) {
    static constexpr std::array<const char*, 4U> kFeatures = {
        "features/pinball_flippers",
        "features/pinball_bumpers",
        "features/pinball_lights",
        "features/pinball_scoring",
    };
    for (const char* fdir : kFeatures) {
        if (auto r = load_feature_from_vfs(vfs_, se, fdir); !r) {
            return r.error();
        }
    }
    auto attach =
        se.eval(R"(
        for _, e in ipairs(world.entities_with("Name")) do
            local n = world.get(e, "Name")
            if n then
                if n.value == "LeftFlipper" then
                    world.add(e, "FlipperControl")
                    world.set(e, "FlipperControl", {
                        side = "left", rest_angle = -0.40, active_angle = 0.50, pressed = false, flips = 0
                    })
                elseif n.value == "RightFlipper" then
                    world.add(e, "FlipperControl")
                    world.set(e, "FlipperControl", {
                        side = "right", rest_angle = 0.40, active_angle = -0.50, pressed = false, flips = 0
                    })
                elseif n.value == "BumperTop" then
                    world.add(e, "BumperState")
                    world.set(e, "BumperState", { channel = 0, points = 500, pitch = 1.00, flash = 0.0, hits = 0 })
                    world.add(e, "TableLightState")
                    world.set(e, "TableLightState", { channel = 0, intensity = 0.0, decay_rate = 2.4 })
                elseif n.value == "BumperLeft" then
                    world.add(e, "BumperState")
                    world.set(e, "BumperState", { channel = 1, points = 500, pitch = 1.15, flash = 0.0, hits = 0 })
                    world.add(e, "TableLightState")
                    world.set(e, "TableLightState", { channel = 1, intensity = 0.0, decay_rate = 2.4 })
                elseif n.value == "BumperRight" then
                    world.add(e, "BumperState")
                    world.set(e, "BumperState", { channel = 2, points = 500, pitch = 1.30, flash = 0.0, hits = 0 })
                    world.add(e, "TableLightState")
                    world.set(e, "TableLightState", { channel = 2, intensity = 0.0, decay_rate = 2.4 })
                elseif n.value == "RolloverLeft" then
                    world.add(e, "RolloverState")
                    world.set(e, "RolloverState", { channel = 3, points = 250, lit = false, hits = 0 })
                    world.add(e, "TableLightState")
                    world.set(e, "TableLightState", { channel = 3, intensity = 0.0, decay_rate = 1.6 })
                elseif n.value == "RolloverRight" then
                    world.add(e, "RolloverState")
                    world.set(e, "RolloverState", { channel = 4, points = 250, lit = false, hits = 0 })
                    world.add(e, "TableLightState")
                    world.set(e, "TableLightState", { channel = 4, intensity = 0.0, decay_rate = 1.6 })
                elseif n.value == "PinballScoreBoard" then
                    world.add(e, "PinballScore", { packaged_vfs = )" +
                std::string(loaded_from_apak_ ? "true" : "false") + R"(, packaged_shaders = )" +
                std::string(has_engine_apak_ ? "true" : "false") + R"(, cooked_shader_loads = )" +
                std::to_string(cooked_shader_loads_) +
                R"( })
                end
            end
        end
        return #world.entities_with("FlipperControl") == 2 and
               #world.entities_with("BumperState") == 3 and
               #world.entities_with("RolloverState") == 2 and
               #world.entities_with("TableLightState") == 5 and
               #world.entities_with("PinballScore") == 1
    )");
    if (!attach || !std::holds_alternative<bool>(attach.value()) ||
        !std::get<bool>(attach.value())) {
        return core::Error::make(core::ErrorCode::ValidationFailed,
                                 attach ? "Pinball Luau component attachment verification failed"
                                        : attach.error().message);
    }
    return core::Result<void>::success();
}

void PinballGame::on_init(app::EngineServices& services) {
    auto* dev = services.rhi();
    auto* cc = services.shader_compiler();
    auto* se = services.script();
    if (!dev || !cc || !se) {
        fail(services, "Pinball requires GPU, ShaderCompiler, and ScriptEngine");
        return;
    }
    if (!mount_game_vfs()) {
        fail(services, "Failed mounting pinball assets via VFS (game.apak or dev directory)");
        return;
    }
    if (has_engine_apak_ || loaded_from_apak_) {
        // Packaged standalone mode: strictly load precompiled SPIR-V from mounted `engine.apak`
        // with empty shader_dir so host source `.slang` directories and `slangc` are never touched.
        renderer_ =
            std::make_unique<render::PbrRenderer>(*dev, *cc, "", make_cooked_shader_loader());
    } else {
        renderer_ = std::make_unique<render::PbrRenderer>(*dev, *cc);
    }
    if (auto r = renderer_->init(); !r) {
        fail(services, "PbrRenderer init failed: " + r.error().message);
        return;
    }
    scene_ = std::make_unique<render::RenderScene>(*dev);
    auto meshes = upload_pinball_assets(*scene_);
    if (!meshes) {
        fail(services, "Failed uploading pinball PBR meshes/textures: " + meshes.error().message);
        return;
    }
    auto tbl = build_pinball_table(services, *scene_, meshes.value());
    if (!tbl) {
        fail(services, "Failed constructing pinball table: " + tbl.error().message);
        return;
    }
    table_ = tbl.value();

    if (auto* ab = services.audio_bridge()) {
        ab->register_default_synth_presets();
    }

    // Input action bindings (keyboard + synthetic agent actions).
    auto& imap = services.input_map();
    imap.bind("launch_plunger", platform::InputBinding::key(platform::KeyCode::Space));
    imap.bind("launch_plunger", platform::InputBinding::key(platform::KeyCode::Down));
    imap.bind("left_flipper", platform::InputBinding::key(platform::KeyCode::LeftShift));
    imap.bind("left_flipper", platform::InputBinding::key(platform::KeyCode::Z));
    imap.bind("left_flipper", platform::InputBinding::key(platform::KeyCode::Left));
    imap.bind("right_flipper", platform::InputBinding::key(platform::KeyCode::RightShift));
    imap.bind("right_flipper", platform::InputBinding::key(platform::KeyCode::M));
    imap.bind("right_flipper", platform::InputBinding::key(platform::KeyCode::Right));

    if (auto r = load_feature_sets(*se); !r) {
        fail(services, "Failed loading Pinball Luau FeatureSets: " + r.error().message);
        return;
    }

    settings_.tonemap = render::TonemapMode::AgX;
    settings_.exposure_ev100 = 0.0f;
    settings_.enable_shadows = true;
    settings_.enable_gtao = true;
    settings_.enable_bloom = true;
    settings_.bloom_intensity = 0.07f;
    settings_.bloom_threshold = 1.25f;
    settings_.gtao_radius = 0.35f;
    settings_.gtao_intensity = 0.85f;
}

void PinballGame::update_plunger_mechanics(app::EngineServices& services) {
    auto* pw = services.physics();
    if (!pw || !table_.plunger_slider.is_valid()) {
        return;
    }
    const bool pulling = services.input().is_action_down("launch_plunger", services.input_map());
    if (pulling) {
        plunger_pulled_ = true;
        (void)pw->set_slider_motor_mode(table_.plunger_slider, physics::MotorMode::Position);
        (void)pw->set_slider_motor_target_position(table_.plunger_slider, 0.10f);
        pw->activate_body(table_.plunger_body);
    } else if (plunger_pulled_) {
        plunger_pulled_ = false;
        ++launch_count_;
        (void)pw->set_slider_motor_mode(table_.plunger_slider, physics::MotorMode::Position);
        (void)pw->set_slider_motor_target_position(table_.plunger_slider, -0.10f);
        pw->activate_body(table_.plunger_body);
        pw->activate_body(table_.ball_body);
        // Apply calibrated up-lane launch velocity if ball is staged in the shooter lane so the
        // spring strike + top-right 45-deg deflector reliably arcs into the upper bumper triangle.
        if (auto btr = pw->get_transform(table_.ball_body); btr.ok()) {
            const math::Vec3 rel = btr.value().position - table_.ball_spawn_world;
            if (math::length(rel) < 0.20f) {
                (void)pw->set_linear_velocity(
                    table_.ball_body, table_to_world_dir(math::Vec3{0.0f, 0.0f, -1.0f}) * 2.55f);
            }
        }
        if (auto* ab = services.audio_bridge()) {
            (void)ab->play_named("plunger_whoosh", table_.ball_spawn_world, true, -2.0f, 1.0f);
        }
        script::ScriptEvent ev{};
        ev.name = "BallLaunched";
        ev.entity = table_.ball;
        ev.payload.emplace_back("launch_count", static_cast<double>(launch_count_));
        ev.payload.emplace_back("tick", static_cast<double>(services.world().current_tick()));
        services.world().events().channel<script::ScriptEvent>().push(std::move(ev));
    }
}

void PinballGame::check_drain_and_bounds(app::EngineServices& services) {
    auto* pw = services.physics();
    if (!pw || !table_.ball_body.is_valid()) {
        return;
    }
    for (const physics::ContactEvent& ce : pw->contact_events()) {
        if (ce.type == physics::ContactEventType::SensorEnter) {
            const world::Entity ea = services.physics_bridge()->find_entity(ce.body_a);
            const world::Entity eb = services.physics_bridge()->find_entity(ce.body_b);
            if ((ea == table_.drain_sensor && eb == table_.ball) ||
                (eb == table_.drain_sensor && ea == table_.ball)) {
                (void)pw->set_transform(table_.ball_body, table_.ball_spawn_world,
                                        math::Quat::identity(), true);
                (void)pw->set_linear_velocity(table_.ball_body, math::Vec3::zero());
                (void)pw->set_angular_velocity(table_.ball_body, math::Vec3::zero());
                break;
            }
        }
    }
}

void PinballGame::on_fixed_update(app::EngineServices& services, double) {
    if (failed_) {
        return;
    }
    update_plunger_mechanics(services);
    check_drain_and_bounds(services);
}

void PinballGame::sync_table_lights_to_render(app::EngineServices& services) {
    auto* se = services.script();
    if (!se || !scene_) {
        return;
    }
    for (uint32_t i = 0U; i < kBumperCount; ++i) {
        const std::string expr =
            "local v = 0; for _, e in ipairs(world.entities_with('TableLightState')) do "
            "local l = world.get(e, 'TableLightState'); if l and l.channel == " +
            std::to_string(i) + " then v = l.intensity end end; return v";
        const float flash = static_cast<float>(std::clamp(eval_number(*se, expr, 0.0), 0.0, 1.0));
        if (const auto* mat = scene_->get_material(table_.bumpers[i].cap_material)) {
            render::MaterialDesc upd = *mat;
            upd.emissive_strength = 1.4f + 4.2f * flash;
            scene_->update_material(table_.bumpers[i].cap_material, upd);
        }
        if (const auto* lt = scene_->get_light(table_.bumpers[i].light)) {
            render::LightDesc upd = *lt;
            upd.intensity = 0.045f + 0.28f * flash;
            scene_->update_light(table_.bumpers[i].light, upd);
        }
    }
    for (uint32_t i = 0U; i < kRolloverCount; ++i) {
        const uint32_t ch = kBumperCount + i;
        const std::string expr =
            "local v = 0; for _, e in ipairs(world.entities_with('TableLightState')) do "
            "local l = world.get(e, 'TableLightState'); if l and l.channel == " +
            std::to_string(ch) + " then v = l.intensity end end; return v";
        const float flash = static_cast<float>(std::clamp(eval_number(*se, expr, 0.0), 0.0, 1.0));
        if (const auto* mat = scene_->get_material(table_.rollovers[i].indicator_material)) {
            render::MaterialDesc upd = *mat;
            upd.emissive_strength = 0.9f + 3.5f * flash;
            scene_->update_material(table_.rollovers[i].indicator_material, upd);
        }
        if (const auto* lt = scene_->get_light(table_.rollovers[i].light)) {
            render::LightDesc upd = *lt;
            upd.intensity = 0.015f + 0.14f * flash;
            scene_->update_light(table_.rollovers[i].light, upd);
        }
    }
}

void PinballGame::on_update(app::EngineServices&, double) {}

bool PinballGame::ensure_headless_target(rhi::IDevice& dev, uint32_t w, uint32_t h) {
    if (headless_rt_.is_valid() && headless_w_ == w && headless_h_ == h) {
        return true;
    }
    rhi::TextureDesc td{w,
                        h,
                        1U,
                        1U,
                        1U,
                        rhi::Format::RGBA8Unorm,
                        rhi::TextureDimension::Tex2D,
                        rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::TransferSrc,
                        "PinballHeadlessColor"};
    auto r = dev.create_texture(td);
    if (!r) {
        return false;
    }
    if (headless_rt_.is_valid()) {
        dev.wait_idle();
        dev.destroy_texture(headless_rt_);
    }
    headless_rt_ = r.value();
    headless_w_ = w;
    headless_h_ = h;
    return true;
}

void PinballGame::on_render(app::EngineServices& services, render::RenderGraph& graph,
                            rhi::TextureHandle backbuffer) {
    auto* dev = services.rhi();
    if (!dev || !renderer_ || !scene_ || failed_) {
        return;
    }
    sync_table_lights_to_render(services);
    if (services.physics_bridge()) {
        services.physics_bridge()->sync_fti_to_render_scene(
            *scene_, static_cast<float>(services.fti_alpha()));
    }

    rhi::TextureHandle color_target = backbuffer;
    uint32_t w = 0U;
    uint32_t h = 0U;
    rhi::Format fmt = rhi::Format::RGBA8Unorm;
    rhi::BarrierLayout final_layout = rhi::BarrierLayout::TransferSrc;
    if (color_target.is_valid()) {
        const auto desc = dev->texture_desc(color_target);
        if (!desc || desc->width == 0U || desc->height == 0U) {
            return;
        }
        w = desc->width;
        h = desc->height;
        fmt = desc->format;
        final_layout = rhi::BarrierLayout::PresentSrc;
    } else {
        w = std::max(services.render_width(), 64U);
        h = std::max(services.render_height(), 64U);
        if (!ensure_headless_target(*dev, w, h)) {
            fail(services, "Failed allocating pinball headless color target");
            return;
        }
        color_target = headless_rt_;
    }

    // Classic over-the-player angled 3D pinball cabinet camera framing bumpers, wood art &
    // flippers.
    const render::RenderCamera cam = render::RenderCamera::from_look_at(
        {0.0f, 1.46f, 1.12f}, {0.0f, 0.34f, -0.06f}, {0.0f, 1.0f, 0.0f}, math::radians(46.0f),
        static_cast<float>(w) / static_cast<float>(h), 0.05f, 25.0f);

    std::vector<render::PassCaptureRequest> caps;
    if (const auto* shot = services.pending_screenshot()) {
        const std::string pass = (shot->pass_name.empty() || shot->pass_name == "final")
                                     ? "TonemapAndGradePass"
                                     : shot->pass_name;
        caps.push_back({pass, shot->output_png_path});
    }
    const render::RenderTargetSpec spec{color_target, w, h, fmt, rhi::BarrierLayout::Undefined,
                                        final_layout};
    if (auto r = renderer_->render_frame(graph, *scene_, cam, settings_, spec, caps); !r) {
        fail(services, "Pinball render_frame failed: " + r.error().message);
        return;
    }
}

void PinballGame::on_shutdown(app::EngineServices& services) {
    auto* dev = services.rhi();
    if (dev) {
        dev->wait_idle();
        if (headless_rt_.is_valid()) {
            dev->destroy_texture(headless_rt_);
            headless_rt_ = {};
        }
    }
    scene_.reset();
    renderer_.reset();
    if (dev) {
        dev->wait_idle();
        validation_errors_ = dev->validation_error_count();
        validation_warnings_ = dev->validation_warning_count();
    }
}

} // namespace astral::pinball
