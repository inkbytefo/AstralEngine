#pragma once

#include "astral/core/result.hpp"
#include "astral/render/render_graph.hpp"
#include "astral/render/render_scene.hpp"
#include "astral/rhi/device.hpp"
#include "astral/shader/compiler.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace astral::render {

// Optional precompiled SPIR-V provider (e.g. loading `<file>.<entry>.spv` from `engine.apak`
// via VFS) so packaged standalone executables initialize with zero dependency on source `.slang`
// directories or `slangc` (ADR-008 / ADR-010).
using ShaderBytecodeLoader = std::function<core::Result<std::vector<uint32_t>>(
    std::string_view shader_file, std::string_view entry_point, shader::ShaderStage stage)>;

struct RenderTargetSpec {
    rhi::TextureHandle color_target;
    uint32_t width = 0U;
    uint32_t height = 0U;
    rhi::Format format = rhi::Format::RGBA8Unorm;
    rhi::BarrierLayout initial_layout = rhi::BarrierLayout::Undefined;
    rhi::BarrierLayout final_layout = rhi::BarrierLayout::ShaderReadOnly;
};

struct PassCaptureRequest {
    std::string pass_name;
    std::string output_png_path;
};

namespace detail {
struct PbrRendererState;
}

// Photoreal Forward+ PBR Renderer orchestrated through declarative SSA RenderGraph (ADR-008).
// Canonical passes:
//   ShadowPass -> DepthNormalPrepass -> GTAOPass -> GTAODenoisePass ->
//   OpaqueForwardPass -> SkyboxPass -> TransparentForwardPass ->
//   BloomPass -> TonemapAndGradePass
class PbrRenderer {
public:
    PbrRenderer(rhi::IDevice& device, shader::ShaderCompiler& compiler, std::string shader_dir = {},
                ShaderBytecodeLoader spirv_loader = {});
    ~PbrRenderer();

    PbrRenderer(const PbrRenderer&) = delete;
    PbrRenderer& operator=(const PbrRenderer&) = delete;

    [[nodiscard]] core::Result<void> init();
    void shutdown() noexcept;
    [[nodiscard]] bool is_initialized() const noexcept;

    // Out-of-frame helper to pre-bake IBL textures when idle (calls device.wait_idle() + a
    // standalone submit; do NOT call between device.begin_frame() and device.end_frame()).
    // Normal rendering does not need this — render_frame() bakes IBL inside the RenderGraph.
    [[nodiscard]] core::Result<void> ensure_ibl_ready(const RenderScene& scene);

    // Records the full PBR pass chain into `graph` (including conditional IBLPrefilterPass when
    // environment_generation() changed). Must be called after device.begin_frame(), at most once
    // per frame per PbrRenderer instance.
    [[nodiscard]] core::Result<void>
    render_frame(RenderGraph& graph, const RenderScene& scene, const RenderCamera& camera,
                 const PbrRenderSettings& settings, const RenderTargetSpec& target,
                 std::span<const PassCaptureRequest> captures = {});

private:
    std::unique_ptr<detail::PbrRendererState> state_;
};

} // namespace astral::render
