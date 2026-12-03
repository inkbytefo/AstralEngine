#include "app_impl.hpp"

#include <algorithm>

namespace astral::app {

core::Result<void> App::Impl::init_gpu() {
    gpu.render_width = config.width;
    gpu.render_height = config.height;
    if (!config.enable_gpu) {
        return core::Result<void>::success();
    }
    rhi::DeviceDesc ddesc{};
    ddesc.backend = rhi::BackendType::Vulkan;
    ddesc.enable_validation = config.enable_validation;
    ddesc.headless = config.headless;
    ddesc.app_name = config.title;
    if (!config.headless && platform.window.has_value()) {
        ddesc.required_instance_extensions = platform.window->required_vulkan_extensions();
    }
    auto dev = rhi::create_device(ddesc);
    if (!dev) {
        return dev.error();
    }
    gpu.device = std::move(dev.value());
    gpu.shader_compiler = std::make_unique<shader::ShaderCompiler>();
    gpu.render_graph = std::make_unique<render::RenderGraph>(*gpu.device, system_alloc);
    if (!config.headless && platform.window.has_value()) {
        gpu.render_width = std::max(platform.window->drawable_width(), 1U);
        gpu.render_height = std::max(platform.window->drawable_height(), 1U);
        auto sc = gpu.device->create_swapchain(
            gpu.render_width, gpu.render_height, config.vsync, [this](void* vk_instance) {
                return platform.window->create_vulkan_surface(vk_instance);
            });
        if (!sc) {
            shutdown_gpu();
            return sc.error();
        }
        gpu.swapchain = sc.value();
    }
    refresh_service_refs();
    return core::Result<void>::success();
}

core::Result<bool> App::Impl::sync_window_swapchain(bool want_capture) {
    if (config.headless || !platform.window.has_value() || !gpu.swapchain.is_valid()) {
        return true;
    }
    const uint32_t dw = platform.window->drawable_width();
    const uint32_t dh = platform.window->drawable_height();
    if (platform.window->is_minimized() || dw == 0U || dh == 0U) {
        gpu.screenshot.clear();
        if (want_capture) {
            return core::Error::make(core::ErrorCode::Unsupported,
                                     "Cannot capture screenshot while minimized");
        }
        return false;
    }
    if (dw != gpu.render_width || dh != gpu.render_height) {
        if (auto rr = gpu.device->resize_swapchain(gpu.swapchain, dw, dh); !rr) {
            gpu.screenshot.clear();
            return rr.error();
        }
        gpu.render_width = dw;
        gpu.render_height = dh;
    }
    return true;
}

namespace {

[[nodiscard]] core::Result<void> finish_gpu_frame(GpuState& gpu, bool acquired, uint32_t img_idx,
                                                  bool sync_wait, bool want_capture) {
    core::Result<void> present_recovery = core::Result<void>::success();
    if (acquired) {
        if (auto pr = gpu.device->present(gpu.swapchain, img_idx); !pr) {
            present_recovery =
                gpu.device->resize_swapchain(gpu.swapchain, gpu.render_width, gpu.render_height);
        }
    }
    auto fr = gpu.render_graph->finalize_frame(sync_wait);
    gpu.screenshot.clear();
    gpu.device->end_frame();
    gpu.rendered_this_frame = true;
    if (!present_recovery) {
        return present_recovery.error();
    }
    if (!fr) {
        return fr.error();
    }
    ++gpu.submitted_frames;
    if (want_capture && gpu.render_graph->executed_capture_count() == 0U) {
        return core::Error::make(core::ErrorCode::NotFound,
                                 "No RenderGraph pass captured requested screenshot");
    }
    return core::Result<void>::success();
}

} // namespace

core::Result<void> App::Impl::render_gpu_frame(bool wait_complete) {
    if (!gpu.device || !gpu.render_graph || !game) {
        return core::Result<void>::success();
    }
    const bool want_capture = gpu.screenshot.active();
    auto ready = sync_window_swapchain(want_capture);
    if (!ready) {
        return ready.error();
    }
    if (!ready.value()) {
        return core::Result<void>::success();
    }
    rhi::TextureHandle backbuffer{};
    uint32_t img_idx = 0U;
    bool acquired = false;

    auto slot = gpu.device->begin_frame();
    if (!slot) {
        gpu.screenshot.clear();
        return slot.error();
    }
    if (gpu.swapchain.is_valid()) {
        auto acq = gpu.device->acquire_next_image(gpu.swapchain, img_idx);
        if (!acq) {
            auto rec =
                gpu.device->resize_swapchain(gpu.swapchain, gpu.render_width, gpu.render_height);
            gpu.screenshot.clear();
            gpu.device->end_frame();
            if (!rec) {
                return rec.error();
            }
            return want_capture ? acq.error() : core::Result<void>::success();
        }
        backbuffer = acq.value();
        acquired = true;
    }

    gpu.render_graph->reset();
    const bool was_quitting = loop.quit_requested;
    game->on_render(*services, *gpu.render_graph, backbuffer);
    auto fail_cleanup = [&](core::Error err) -> core::Result<void> {
        gpu.screenshot.clear();
        if (acquired) {
            (void)gpu.device->resize_swapchain(gpu.swapchain, gpu.render_width, gpu.render_height);
        }
        gpu.device->end_frame();
        return err;
    };
    if (!was_quitting && loop.quit_requested) {
        return fail_cleanup(
            core::Error::make(core::ErrorCode::Unsupported, "Render aborted during on_render"));
    }
    if (auto cr = gpu.render_graph->compile(); !cr) {
        return fail_cleanup(cr.error());
    }
    auto cmd = gpu.device->begin_command_list(rhi::QueueType::Graphics);
    if (!cmd) {
        return fail_cleanup(cmd.error());
    }
    if (auto er = gpu.render_graph->execute(*cmd.value(), true); !er) {
        (void)gpu.device->submit(*cmd.value(), true);
        return fail_cleanup(er.error());
    }
    const bool sync_wait = wait_complete || want_capture;
    if (auto sr = gpu.device->submit(*cmd.value(), sync_wait); !sr) {
        return fail_cleanup(sr.error());
    }
    return finish_gpu_frame(gpu, acquired, img_idx, sync_wait, want_capture);
}

void App::Impl::shutdown_gpu() noexcept {
    if (gpu.device) {
        gpu.device->wait_idle();
    }
    if (gpu.render_graph) {
        gpu.render_graph->release_transient_pool();
        gpu.render_graph.reset();
    }
    gpu.shader_compiler.reset();
    if (gpu.device && gpu.swapchain.is_valid()) {
        gpu.device->destroy_swapchain(gpu.swapchain);
        gpu.swapchain = {};
    }
    gpu.device.reset();
}

} // namespace astral::app
