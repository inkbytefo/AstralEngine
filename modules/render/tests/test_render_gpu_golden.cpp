#include "astral/core/math.hpp"
#include "astral/render/image_io.hpp"
#include "astral/render/render_graph.hpp"
#include "astral/rhi/device.hpp"
#include "astral/shader/compiler.hpp"

#include "astral_test.hpp"

#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <vector>

namespace {

namespace fs = std::filesystem;

struct CubeVertex {
    float pos[3];
    float normal[3];
};

struct CompactCubePush {
    float mvp[16];       // 64 bytes
    float light_dir[4];  // 16 bytes
    float base_color[4]; // 16 bytes
};
static_assert(sizeof(CompactCubePush) <= astral::rhi::kMaxPushConstantBytes);

constexpr const char* kLitCubeSlang = R"(
struct Push {
    float4x4 mvp;
    float4 light_dir;
    float4 base_color;
};
[[vk::push_constant]] Push pc;

struct VsIn {
    float3 pos : POSITION;
    float3 normal : NORMAL;
};

struct VsOut {
    float4 clip_pos : SV_Position;
    float3 normal : NORMAL;
};

[shader("vertex")]
VsOut vs_main(VsIn input) {
    VsOut o;
    o.clip_pos = mul(pc.mvp, float4(input.pos, 1.0));
    o.normal = input.normal;
    return o;
}

[shader("fragment")]
float4 fs_main(VsOut input) : SV_Target {
    float3 n = normalize(input.normal);
    float3 l = normalize(pc.light_dir.xyz);
    float ndotl = max(dot(n, l), 0.0);
    float3 lit = pc.base_color.rgb * (0.18 + 0.82 * ndotl);
    return float4(saturate(lit), 1.0);
}
)";

std::pair<std::vector<CubeVertex>, std::vector<uint16_t>> make_unit_cube() {
    std::vector<CubeVertex> v;
    std::vector<uint16_t> idx;
    auto add_face = [&](std::array<float, 3> n, std::array<float, 3> a, std::array<float, 3> b,
                        std::array<float, 3> c, std::array<float, 3> d) {
        const auto base = static_cast<uint16_t>(v.size());
        v.push_back({{a[0], a[1], a[2]}, {n[0], n[1], n[2]}});
        v.push_back({{b[0], b[1], b[2]}, {n[0], n[1], n[2]}});
        v.push_back({{c[0], c[1], c[2]}, {n[0], n[1], n[2]}});
        v.push_back({{d[0], d[1], d[2]}, {n[0], n[1], n[2]}});
        idx.insert(idx.end(),
                   {base, static_cast<uint16_t>(base + 1U), static_cast<uint16_t>(base + 2U), base,
                    static_cast<uint16_t>(base + 2U), static_cast<uint16_t>(base + 3U)});
    };
    add_face({0, 0, 1}, {-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1});
    add_face({0, 0, -1}, {1, -1, -1}, {-1, -1, -1}, {-1, 1, -1}, {1, 1, -1});
    add_face({1, 0, 0}, {1, -1, 1}, {1, -1, -1}, {1, 1, -1}, {1, 1, 1});
    add_face({-1, 0, 0}, {-1, -1, -1}, {-1, -1, 1}, {-1, 1, 1}, {-1, 1, -1});
    add_face({0, 1, 0}, {-1, 1, 1}, {1, 1, 1}, {1, 1, -1}, {-1, 1, -1});
    add_face({0, -1, 0}, {-1, -1, -1}, {1, -1, -1}, {1, -1, 1}, {-1, -1, 1});
    return {std::move(v), std::move(idx)};
}

struct ScopedTempDir {
    fs::path path;
    explicit ScopedTempDir(const char* name)
        : path(fs::temp_directory_path() /
               (std::string("astral_gpu_golden_") + name + "_" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))) {
        fs::create_directories(path);
    }
    ~ScopedTempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

} // namespace

ASTRAL_TEST(render_gpu_slang_lit_cube_render_graph_and_golden_capture) {
    using namespace astral;
    using namespace astral::render;

    ScopedTempDir tmp("lit_cube");

    // 1. Compile real Slang vertex & fragment shaders to SPIR-V 1.6 (validated with spirv-val).
    shader::ShaderCompiler compiler;
    ASTRAL_REQUIRE(compiler.is_available());
    shader::ShaderCompileRequest vs_req{};
    vs_req.source_code = kLitCubeSlang;
    vs_req.entry_point = "vs_main";
    vs_req.stage = shader::ShaderStage::Vertex;
    vs_req.validate_spirv = true;
    shader::ShaderCompileRequest fs_req{};
    fs_req.source_code = kLitCubeSlang;
    fs_req.entry_point = "fs_main";
    fs_req.stage = shader::ShaderStage::Fragment;
    fs_req.validate_spirv = true;
    auto vs = compiler.compile(vs_req);
    auto fs_sh = compiler.compile(fs_req);
    ASTRAL_REQUIRE(vs.ok() && fs_sh.ok());

    // 2. Boot headless Vulkan 1.3 RHI with Validation Layers enabled.
    rhi::DeviceDesc ddesc{};
    ddesc.backend = rhi::BackendType::Vulkan;
    ddesc.enable_validation = true;
    ddesc.headless = true;
    ddesc.app_name = "AstralPhase2LitCubeGolden";
    auto dev_res = rhi::create_device(ddesc);
    ASTRAL_REQUIRE(dev_res.ok());
    rhi::IDevice& dev = *dev_res.value();

    // 3. Upload cube geometry via async TransferEngine.
    const auto [verts, indices] = make_unit_cube();
    const uint64_t vb_bytes = verts.size() * sizeof(CubeVertex);
    const uint64_t ib_bytes = indices.size() * sizeof(uint16_t);
    rhi::BufferDesc vb_desc{};
    vb_desc.size = vb_bytes;
    vb_desc.usage = rhi::BufferUsage::Vertex | rhi::BufferUsage::TransferDst;
    vb_desc.memory = rhi::MemoryUsage::GpuOnly;
    vb_desc.debug_name = "CubeVB";
    rhi::BufferDesc ib_desc{};
    ib_desc.size = ib_bytes;
    ib_desc.usage = rhi::BufferUsage::Index | rhi::BufferUsage::TransferDst;
    ib_desc.memory = rhi::MemoryUsage::GpuOnly;
    ib_desc.debug_name = "CubeIB";
    auto vb = dev.create_buffer(vb_desc);
    auto ib = dev.create_buffer(ib_desc);
    ASTRAL_REQUIRE(vb.ok() && ib.ok());

    auto t1 = dev.upload_buffer_async(
        vb.value(), 0U,
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(verts.data()), vb_bytes));
    auto t2 = dev.upload_buffer_async(
        ib.value(), 0U,
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(indices.data()), ib_bytes));
    ASTRAL_REQUIRE(t1.ok() && t2.ok());
    dev.wait_token(t1.value());
    dev.wait_token(t2.value());

    // 4. Create Reverse-Z Graphics Pipeline (ADR-006 / ADR-008).
    rhi::GraphicsPipelineDesc pdesc{};
    pdesc.vertex_spirv = vs.value().spirv;
    pdesc.fragment_spirv = fs_sh.value().spirv;
    pdesc.vertex_entry = "vs_main";
    pdesc.fragment_entry = "fs_main";
    pdesc.vertex_bindings = {rhi::VertexBinding{0U, sizeof(CubeVertex), false}};
    pdesc.vertex_attributes = {
        rhi::VertexAttribute{0U, 0U, rhi::Format::RGB32Sfloat, 0U},
        rhi::VertexAttribute{1U, 0U, rhi::Format::RGB32Sfloat, 12U},
    };
    pdesc.color_formats = {rhi::Format::RGBA8Unorm};
    pdesc.depth_format = rhi::Format::D32Sfloat;
    pdesc.depth_test = true;
    pdesc.depth_write = true;
    pdesc.depth_compare = rhi::CompareOp::Greater; // Reverse-Z
    pdesc.cull_mode = rhi::CullMode::Back;
    // perspective_reverse_z_rh flips Y for Vulkan NDC (+Y up -> top of framebuffer),
    // preserving CCW winding visually on screen with positive VkViewport height.
    pdesc.front_face = rhi::FrontFace::CounterClockwise;
    pdesc.push_constant_size = sizeof(CompactCubePush);
    pdesc.debug_name = "LitCubePipeline";
    auto pipe = dev.create_graphics_pipeline(pdesc);
    ASTRAL_REQUIRE(pipe.ok());

    // 5. Render deterministic frames via RenderGraph + capture_pass PNG readback!
    core::SystemAllocator alloc;
    RenderGraph rg(dev, alloc);
    constexpr uint32_t kW = 128U;
    constexpr uint32_t kH = 128U;

    auto render_frame = [&](const math::Vec4& base_color, const fs::path& png_path) {
        const math::Quat qy = math::Quat::from_axis_angle({0.0f, 1.0f, 0.0f}, 0.55f);
        const math::Quat qx = math::Quat::from_axis_angle({1.0f, 0.0f, 0.0f}, 0.35f);
        const math::Mat4 model = math::Mat4::from_quat(qy * qx);
        const math::Mat4 view =
            math::Mat4::look_at_rh({0.0f, 0.4f, 4.0f}, {0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
        const math::Mat4 proj =
            math::Mat4::perspective_reverse_z_rh(math::kPi / 3.0f, 1.0f, 0.1f, 100.0f);
        // Slang default RowMajor + OpVectorTimesMatrix matches column-major math::Mat4 directly!
        const math::Mat4 mvp = proj * view * model;

        CompactCubePush pc{};
        std::memcpy(pc.mvp, &mvp.cols[0].x, sizeof(pc.mvp));
        const math::Vec3 ldir = math::normalize(math::Vec3{0.6f, 0.8f, 0.5f});
        pc.light_dir[0] = ldir.x;
        pc.light_dir[1] = ldir.y;
        pc.light_dir[2] = ldir.z;
        pc.light_dir[3] = 0.0f;
        pc.base_color[0] = base_color.x;
        pc.base_color[1] = base_color.y;
        pc.base_color[2] = base_color.z;
        pc.base_color[3] = base_color.w;

        rhi::TextureDesc col_desc{};
        col_desc.width = kW;
        col_desc.height = kH;
        col_desc.format = rhi::Format::RGBA8Unorm;
        col_desc.usage = rhi::TextureUsage::ColorAttachment;
        rhi::TextureDesc dep_desc{};
        dep_desc.width = kW;
        dep_desc.height = kH;
        dep_desc.format = rhi::Format::D32Sfloat;
        dep_desc.usage = rhi::TextureUsage::DepthStencilAttachment;

        rg.reset();
        RGTextureHandle color_rt{};
        RGTextureHandle depth_rt{};
        rg.add_pass(
            "UnusedDebugPass", rhi::QueueType::Graphics,
            [&](RGPassBuilder& b) {
                auto dead = b.create_texture(col_desc);
                (void)b.write(dead, RGResourceUsage::ColorAttachment);
            },
            [](rhi::ICommandList&, const RGPassResources&) {});

        rg.add_pass(
            "LitCubePass", rhi::QueueType::Graphics,
            [&](RGPassBuilder& b) {
                color_rt = b.create_texture(col_desc);
                depth_rt = b.create_texture(dep_desc);
                color_rt = b.write(color_rt, RGResourceUsage::ColorAttachment);
                depth_rt = b.write(depth_rt, RGResourceUsage::DepthStencilWrite);
            },
            [&](rhi::ICommandList& cmd, const RGPassResources& res) {
                rhi::RenderingInfo ri{};
                ri.width = kW;
                ri.height = kH;
                ri.color_attachments.push_back(rhi::ColorAttachmentDesc{
                    .texture = res.texture(color_rt),
                    .load_op = rhi::LoadOp::Clear,
                    .store_op = rhi::StoreOp::Store,
                    .clear_color = {0.06f, 0.08f, 0.12f, 1.0f},
                });
                ri.depth_attachment = rhi::DepthAttachmentDesc{
                    .texture = res.texture(depth_rt),
                    .load_op = rhi::LoadOp::Clear,
                    .store_op = rhi::StoreOp::DontCare,
                    .clear_depth = 0.0f, // Reverse-Z far plane
                };
                cmd.begin_rendering(ri);
                cmd.set_viewport(
                    {0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH), 0.0f, 1.0f});
                cmd.set_scissor({0, 0, kW, kH});
                cmd.bind_pipeline(pipe.value());
                cmd.push_constants(
                    rhi::ShaderStage::All, 0U,
                    std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&pc), sizeof(pc)));
                cmd.bind_vertex_buffer(0U, vb.value(), 0U);
                cmd.bind_index_buffer(ib.value(), false, 0U);
                cmd.draw_indexed(static_cast<uint32_t>(indices.size()), 1U, 0U, 0, 0U);
                cmd.end_rendering();
            });
        rg.request_capture("LitCubePass", color_rt, png_path.string());

        ASTRAL_REQUIRE(rg.compile().ok());
        ASTRAL_REQUIRE(dev.begin_frame().ok());
        auto cmd = dev.begin_command_list(rhi::QueueType::Graphics);
        ASTRAL_REQUIRE(cmd.ok());
        ASTRAL_REQUIRE(rg.execute(*cmd.value(), true).ok());
        ASTRAL_REQUIRE(dev.submit(*cmd.value(), true).ok());
        ASTRAL_REQUIRE(rg.finalize_frame(true).ok());
        dev.end_frame();
    };

    const fs::path golden_png = tmp.path / "lit_cube_golden.png";
    const fs::path repeat_png = tmp.path / "lit_cube_repeat.png";
    const fs::path shifted_png = tmp.path / "lit_cube_shifted.png";
    const fs::path diff_png = tmp.path / "lit_cube_diff.png";

    render_frame({0.85f, 0.42f, 0.20f, 1.0f}, golden_png);
    ASTRAL_CHECK(rg.last_stats().culled_passes == 1U);
    ASTRAL_CHECK(rg.last_stats().executed_passes == 1U);

    // Verify rendered cube pixels: corner is dark clear color, center is warm lit cube face!
    auto img = read_png(golden_png.string());
    ASTRAL_REQUIRE(img.ok());
    const auto& px = img.value().pixels;
    ASTRAL_CHECK(px[0] < 30U && px[1] < 35U && px[2] < 45U); // top-left background
    const size_t center = (static_cast<size_t>(kH / 2U) * kW + (kW / 2U)) * 4U;
    ASTRAL_CHECK(px[center + 0U] > 80U); // warm orange-red cube visible in center!

    // Deterministic repeatability golden check + mismatch diff check.
    render_frame({0.85f, 0.42f, 0.20f, 1.0f}, repeat_png);
    auto match = compare_png_files(repeat_png.string(), golden_png.string());
    ASTRAL_REQUIRE(match.ok());
    ASTRAL_CHECK(match.value().passed);
    ASTRAL_CHECK(match.value().max_channel_delta == 0U);

    render_frame({0.20f, 0.85f, 0.45f, 1.0f}, shifted_png);
    auto mismatch = compare_png_files(shifted_png.string(), golden_png.string(), diff_png.string());
    ASTRAL_REQUIRE(mismatch.ok());
    ASTRAL_CHECK(!mismatch.value().passed);
    ASTRAL_CHECK(fs::exists(diff_png));

    rg.release_transient_pool();
    dev.destroy_pipeline(pipe.value());
    dev.destroy_buffer(ib.value());
    dev.destroy_buffer(vb.value());
    dev.wait_idle();

    // Hard CI gate: ZERO Vulkan Validation Layer errors or warnings!
    ASTRAL_CHECK(dev.validation_error_count() == 0U);
    ASTRAL_CHECK(dev.validation_warning_count() == 0U);
}

ASTRAL_TEST_MAIN()
