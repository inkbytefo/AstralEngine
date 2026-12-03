#include "astral/app/app.hpp"
#include "astral/render/pbr_renderer.hpp"
#include "astral/render/render_scene.hpp"

#include "cornell_assets.hpp"

#include <iostream>
#include <memory>
#include <vector>

namespace {

using namespace astral;

class CornellBoxGame final : public app::IGame {
public:
    void on_init(app::EngineServices& s) override {
        auto* dev = s.rhi();
        auto* cc = s.shader_compiler();
        if (!dev || !cc) {
            fail(s, "GPU device or shader compiler unavailable");
            return;
        }
        renderer_ = std::make_unique<render::PbrRenderer>(*dev, *cc);
        if (auto r = renderer_->init(); !r) {
            fail(s, "PbrRenderer init failed: " + r.error().message);
            return;
        }
        scene_ = std::make_unique<render::RenderScene>(*dev);
        if (auto r = cornell::populate_cornell_box_scene(*scene_); !r) {
            fail(s, "Scene setup failed: " + r.error().message);
            return;
        }
        settings_.tonemap = render::TonemapMode::AgX;
        settings_.exposure_ev100 = 0.15f;
        settings_.enable_shadows = true;
        settings_.enable_gtao = true;
        settings_.enable_bloom = true;
        settings_.bloom_intensity = 0.09f;
        settings_.bloom_threshold = 1.2f;
        settings_.gtao_radius = 0.45f;
        settings_.gtao_intensity = 1.0f;
    }

    void on_render(app::EngineServices& s, render::RenderGraph& graph,
                   rhi::TextureHandle backbuffer) override {
        auto* dev = s.rhi();
        if (!dev || !renderer_ || !scene_ || failed_) {
            return;
        }

        rhi::TextureHandle color_target = backbuffer;
        uint32_t w = 0U;
        uint32_t h = 0U;
        rhi::Format fmt = rhi::Format::RGBA8Unorm;
        rhi::BarrierLayout final_layout = rhi::BarrierLayout::TransferSrc;

        if (color_target.is_valid()) {
            const auto desc = dev->texture_desc(color_target);
            if (!desc || desc->width == 0U || desc->height == 0U) {
                return; // Minimized swapchain frame.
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
            {0.0f, 1.50f, 3.85f}, {0.0f, 1.42f, 0.0f}, {0.0f, 1.0f, 0.0f}, math::radians(46.0f),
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
    }

    [[nodiscard]] bool failed() const noexcept { return failed_; }

private:
    void fail(app::EngineServices& s, const std::string& msg) {
        failed_ = true;
        s.logger().error("cornell", msg);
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
                            "CornellHeadlessColor"};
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
    rhi::TextureHandle headless_rt_{};
    uint32_t headless_w_ = 0U;
    uint32_t headless_h_ = 0U;
    bool failed_ = false;
};

} // namespace

int main(int argc, char** argv) {
    app::AppConfig cfg{};
    cfg.title = "AstralEngine v4 — Cornell Box PBR Showcase";
    cfg.scene_name = "cornell_box";
    cfg.width = 960U;
    cfg.height = 720U;
    cfg.enable_gpu = true;
    cfg.enable_validation = true;

    if (auto r = app::parse_cli_args(argc, argv, cfg); !r) {
        std::cerr << r.error().message << "\n";
        return 1;
    }

    app::App application(cfg);
    CornellBoxGame game;
    const int rc = application.run(game);
    if (rc != 0 || game.failed() || application.render_error_count() > 0U ||
        (cfg.enable_gpu && application.rendered_gpu_frames() == 0U)) {
        return 1;
    }
    return 0;
}
