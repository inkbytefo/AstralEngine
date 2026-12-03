#include "astral/app/app.hpp"
#include "astral/core/visitor.hpp"
#include "astral/render/pbr_renderer.hpp"
#include "astral/render/render_scene.hpp"

#include "scene_assets.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#ifndef INTEGRATION_SCENE_FEATURES_DIR
#define INTEGRATION_SCENE_FEATURES_DIR ""
#endif

namespace {

using namespace astral;

[[nodiscard]] core::Result<std::string> read_text_file(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        return core::Error::make(core::ErrorCode::NotFound,
                                 "Failed opening file: " + path.string());
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

void read_string_array(const core::JsonValue& obj, const char* key, std::vector<std::string>& out) {
    const auto* arr_val = obj.find(key);
    if (!arr_val || !arr_val->is_array()) {
        return;
    }
    if (const auto* arr = arr_val->as_array()) {
        for (const auto& item : *arr) {
            if (item.is_string()) {
                out.emplace_back(item.as_string());
            }
        }
    }
}

[[nodiscard]] core::Result<void> load_feature_from_dir(script::ScriptEngine& se,
                                                       const std::filesystem::path& dir) {
    auto json_res = read_text_file(dir / "feature.json");
    if (!json_res) {
        return json_res.error();
    }
    auto parsed = core::parse_json(json_res.value());
    if (!parsed || !parsed.value().is_object()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Invalid feature.json in " + dir.string());
    }
    const auto& obj = parsed.value();
    const auto* name_val = obj.find("name");
    if (!name_val || !name_val->is_string() || name_val->as_string().empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Missing feature 'name' in " + dir.string());
    }

    script::FeatureManifest manifest{};
    manifest.name = std::string(name_val->as_string());
    read_string_array(obj, "owned_components", manifest.owned_components);
    read_string_array(obj, "emitted_events", manifest.emitted_events);
    read_string_array(obj, "consumed_events", manifest.consumed_events);
    read_string_array(obj, "script_files", manifest.script_files);

    std::vector<std::pair<std::string, std::string>> sources;
    sources.reserve(manifest.script_files.size());
    for (const std::string& rel : manifest.script_files) {
        const std::filesystem::path script_path = dir / rel;
        auto src = read_text_file(script_path);
        if (!src) {
            return src.error();
        }
        sources.emplace_back(script_path.stem().string(), std::move(src.value()));
    }
    return se.load_feature(manifest, sources);
}

class IntegrationSceneGame final : public app::IGame {
public:
    void on_init(app::EngineServices& s) override {
        auto* dev = s.rhi();
        auto* cc = s.shader_compiler();
        auto* se = s.script();
        if (!dev || !cc || !se) {
            fail(s, "Required subsystems (GPU, ShaderCompiler, or ScriptEngine) unavailable");
            return;
        }
        renderer_ = std::make_unique<render::PbrRenderer>(*dev, *cc);
        if (auto r = renderer_->init(); !r) {
            fail(s, "PbrRenderer init failed: " + r.error().message);
            return;
        }
        scene_ = std::make_unique<render::RenderScene>(*dev);
        auto h = integration::populate_integration_scene(s, *scene_);
        if (!h) {
            fail(s, "Scene setup failed: " + h.error().message);
            return;
        }
        handles_ = h.value();
        s.input_map().bind("flip_paddle", platform::InputBinding::key(platform::KeyCode::Space));

        const std::filesystem::path froot(INTEGRATION_SCENE_FEATURES_DIR);
        if (auto r = load_feature_from_dir(*se, froot / "bumper_rules"); !r) {
            fail(s, "Failed loading bumper_rules FeatureSet: " + r.error().message);
            return;
        }
        if (auto r = load_feature_from_dir(*se, froot / "score_tracker"); !r) {
            fail(s, "Failed loading score_tracker FeatureSet: " + r.error().message);
            return;
        }

        auto attach_res = se->eval(R"(
            for _, e in ipairs(world.entities_with("Name")) do
                local n = world.get(e, "Name")
                if n then
                    if n.value == "IntegrationBumper" then
                        world.add(e, "HitFlash")
                    elseif n.value == "IntegrationPaddle" then
                        world.add(e, "PaddleTag")
                    elseif n.value == "IntegrationScore" then
                        world.add(e, "ScoreState")
                    end
                end
            end
            return #world.entities_with("HitFlash") == 1 and
                   #world.entities_with("PaddleTag") == 1 and
                   #world.entities_with("ScoreState") == 1
        )");
        if (!attach_res || !std::holds_alternative<bool>(attach_res.value()) ||
            !std::get<bool>(attach_res.value())) {
            fail(s, attach_res ? "Failed attaching dynamic Luau components"
                               : "Failed attaching dynamic Luau components: " +
                                     attach_res.error().message);
            return;
        }

        settings_.tonemap = render::TonemapMode::AgX;
        settings_.exposure_ev100 = 0.25f;
        settings_.enable_shadows = true;
        settings_.enable_gtao = true;
        settings_.enable_bloom = true;
        settings_.bloom_intensity = 0.08f;
        settings_.bloom_threshold = 1.15f;
        settings_.gtao_radius = 0.45f;
        settings_.gtao_intensity = 1.0f;
    }

    void on_update(app::EngineServices& s, double dt) override {
        if (!scene_ || failed_) {
            return;
        }
        if (s.physics_bridge()) {
            const uint64_t total_contacts = s.physics_bridge()->total_contact_events();
            if (total_contacts > prev_contacts_) {
                flash_intensity_ = 1.0f;
                prev_contacts_ = total_contacts;
            } else {
                flash_intensity_ = std::max(0.0f, flash_intensity_ - static_cast<float>(dt) * 1.2f);
            }
            if (const auto* cur = scene_->get_light(handles_.bumper_light)) {
                render::LightDesc updated = *cur;
                updated.intensity = 2.5f + 16.0f * flash_intensity_;
                scene_->update_light(handles_.bumper_light, updated);
            }
        }
    }

    void on_render(app::EngineServices& s, render::RenderGraph& graph,
                   rhi::TextureHandle backbuffer) override {
        auto* dev = s.rhi();
        if (!dev || !renderer_ || !scene_ || failed_) {
            return;
        }
        if (s.physics_bridge()) {
            s.physics_bridge()->sync_fti_to_render_scene(*scene_,
                                                         static_cast<float>(s.fti_alpha()));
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
            w = std::max(s.render_width(), 64U);
            h = std::max(s.render_height(), 64U);
            if (!ensure_headless_target(*dev, w, h)) {
                fail(s, "Failed allocating headless color target");
                return;
            }
            color_target = headless_rt_;
        }

        const render::RenderCamera cam = render::RenderCamera::from_look_at(
            {0.0f, 2.35f, 2.95f}, {0.0f, 0.25f, -0.35f}, {0.0f, 1.0f, 0.0f}, math::radians(44.0f),
            static_cast<float>(w) / static_cast<float>(h), 0.05f, 30.0f);

        std::vector<render::PassCaptureRequest> caps;
        if (const auto* shot = s.pending_screenshot()) {
            const std::string pass =
                shot->pass_name.empty() ? "TonemapAndGradePass" : shot->pass_name;
            caps.push_back({pass, shot->output_png_path});
        }
        const render::RenderTargetSpec spec{color_target, w, h, fmt, rhi::BarrierLayout::Undefined,
                                            final_layout};
        if (auto r = renderer_->render_frame(graph, *scene_, cam, settings_, spec, caps); !r) {
            fail(s, "render_frame failed: " + r.error().message);
            return;
        }
    }

    void on_shutdown(app::EngineServices& s) override {
        auto* dev = s.rhi();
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

    [[nodiscard]] bool failed() const noexcept { return failed_; }
    [[nodiscard]] uint32_t validation_error_count() const noexcept { return validation_errors_; }
    [[nodiscard]] uint32_t validation_warning_count() const noexcept {
        return validation_warnings_;
    }

private:
    void fail(app::EngineServices& s, const std::string& msg) {
        failed_ = true;
        s.logger().error("integration", msg);
        s.request_quit();
    }

    bool ensure_headless_target(rhi::IDevice& dev, uint32_t w, uint32_t h) {
        if (headless_rt_.is_valid() && headless_w_ == w && headless_h_ == h) {
            return true;
        }
        if (headless_rt_.is_valid()) {
            dev.destroy_texture(headless_rt_);
            headless_rt_ = {};
        }
        rhi::TextureDesc td{w,
                            h,
                            1U,
                            1U,
                            1U,
                            rhi::Format::RGBA8Unorm,
                            rhi::TextureDimension::Tex2D,
                            rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::TransferSrc,
                            "IntegrationHeadlessColor"};
        auto r = dev.create_texture(td);
        if (!r) {
            return false;
        }
        headless_rt_ = r.value();
        headless_w_ = w;
        headless_h_ = h;
        return true;
    }

    std::unique_ptr<render::PbrRenderer> renderer_;
    std::unique_ptr<render::RenderScene> scene_;
    render::PbrRenderSettings settings_{};
    integration::IntegrationSceneHandles handles_{};
    rhi::TextureHandle headless_rt_{};
    uint32_t headless_w_ = 0U;
    uint32_t headless_h_ = 0U;
    uint64_t prev_contacts_ = 0U;
    uint32_t validation_errors_ = 0U;
    uint32_t validation_warnings_ = 0U;
    float flash_intensity_ = 0.0f;
    bool failed_ = false;
};

[[nodiscard]] bool verify_agent_responses(const std::vector<std::string>& responses) {
    bool ok = true;
    bool saw_raycast = false;
    bool raycast_hit = false;
    bool saw_audio_stats = false;
    int64_t last_audio_plays = -1;
    for (const std::string& resp : responses) {
        auto parsed = core::parse_json(resp);
        if (!parsed || !parsed.value().is_object() || parsed.value().find("error") != nullptr) {
            std::cerr << "Agent script RPC error: " << resp << "\n";
            ok = false;
            continue;
        }
        const auto* res = parsed.value().find("result");
        if (!res || !res->is_object()) {
            continue;
        }
        if (const auto* hit = res->find("hit"); hit && hit->is_bool()) {
            saw_raycast = true;
            raycast_hit = raycast_hit || hit->as_bool();
        }
        if (const auto* plays = res->find("total_plays"); plays && plays->is_int()) {
            saw_audio_stats = true;
            last_audio_plays = plays->as_int();
        }
    }
    if (saw_raycast && !raycast_hit) {
        std::cerr << "Expected physics.raycast to hit ball\n";
        ok = false;
    }
    if (saw_audio_stats && last_audio_plays < 1) {
        std::cerr << "Expected audio.get_stats total_plays >= 1\n";
        ok = false;
    }
    return ok;
}

} // namespace

int main(int argc, char** argv) {
    app::AppConfig cfg{};
    cfg.title = "AstralEngine v4 — All-Features Integration Scene";
    cfg.scene_name = "integration_scene";
    cfg.width = 960U;
    cfg.height = 720U;
    cfg.fixed_dt = 1.0 / 120.0;
    cfg.enable_gpu = true;
    cfg.enable_validation = true;
    cfg.enable_physics = true;
    cfg.enable_audio = true;
    cfg.enable_script = true;

    if (auto r = app::parse_cli_args(argc, argv, cfg); !r) {
        std::cerr << r.error().message << "\n";
        return 1;
    }

    app::App application(cfg);
    IntegrationSceneGame game;
    const int rc = application.run(game);
    const bool rpc_ok = verify_agent_responses(application.last_script_responses());
    if (rc != 0 || game.failed() || !rpc_ok || game.validation_error_count() > 0U ||
        game.validation_warning_count() > 0U || application.render_error_count() > 0U ||
        application.script_error_count() > 0U ||
        (cfg.enable_gpu && application.rendered_gpu_frames() == 0U)) {
        return 1;
    }
    return 0;
}
