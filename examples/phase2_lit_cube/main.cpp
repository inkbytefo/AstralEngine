#include "astral/app/app.hpp"
#include "astral/core/math.hpp"

#include <array>
#include <cstring>
#include <iostream>
#include <vector>

namespace {

using namespace astral;

struct CubeVertex {
    float pos[3];
    float normal[3];
};

struct CubePush {
    float mvp[16];
    float light_dir[4];
    float base_color[4];
};
static_assert(sizeof(CubePush) <= rhi::kMaxPushConstantBytes);

constexpr const char* kLitCubeShader = R"(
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
    float3 lit = pc.base_color.rgb * (0.20 + 0.80 * ndotl);
    return float4(saturate(lit), 1.0);
}
)";

std::pair<std::vector<CubeVertex>, std::vector<uint16_t>> build_cube_mesh() {
    std::vector<CubeVertex> v;
    std::vector<uint16_t> idx;
    auto face = [&](std::array<float, 3> n, std::array<float, 3> a, std::array<float, 3> b,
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
    face({0, 0, 1}, {-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1});
    face({0, 0, -1}, {1, -1, -1}, {-1, -1, -1}, {-1, 1, -1}, {1, 1, -1});
    face({1, 0, 0}, {1, -1, 1}, {1, -1, -1}, {1, 1, -1}, {1, 1, 1});
    face({-1, 0, 0}, {-1, -1, -1}, {-1, -1, 1}, {-1, 1, 1}, {-1, 1, -1});
    face({0, 1, 0}, {-1, 1, 1}, {1, 1, 1}, {1, 1, -1}, {-1, 1, -1});
    face({0, -1, 0}, {-1, -1, -1}, {1, -1, -1}, {1, -1, 1}, {-1, -1, 1});
    return {std::move(v), std::move(idx)};
}

class Phase2LitCubeGame final : public app::IGame {
public:
    Phase2LitCubeGame(uint32_t width, uint32_t height) : width_(width), height_(height) {}

    void on_init(app::EngineServices& s) override {
        auto* dev = s.rhi();
        auto* cc = s.shader_compiler();
        if (!dev || !cc) {
            return;
        }
        shader::ShaderCompileRequest vs_req{};
        vs_req.source_code = kLitCubeShader;
        vs_req.entry_point = "vs_main";
        vs_req.stage = shader::ShaderStage::Vertex;
        shader::ShaderCompileRequest fs_req{};
        fs_req.source_code = kLitCubeShader;
        fs_req.entry_point = "fs_main";
        fs_req.stage = shader::ShaderStage::Fragment;

        auto vs = cc->compile(vs_req);
        auto fs = cc->compile(fs_req);
        if (!vs || !fs) {
            s.logger().error("phase2", "Failed to compile Slang lit cube shaders");
            s.request_quit();
            return;
        }

        const auto [verts, indices] = build_cube_mesh();
        index_count_ = static_cast<uint32_t>(indices.size());
        rhi::BufferDesc vbd{};
        vbd.size = verts.size() * sizeof(CubeVertex);
        vbd.usage = rhi::BufferUsage::Vertex | rhi::BufferUsage::TransferDst;
        vbd.memory = rhi::MemoryUsage::GpuOnly;
        rhi::BufferDesc ibd{};
        ibd.size = indices.size() * sizeof(uint16_t);
        ibd.usage = rhi::BufferUsage::Index | rhi::BufferUsage::TransferDst;
        ibd.memory = rhi::MemoryUsage::GpuOnly;

        auto vb = dev->create_buffer(vbd);
        if (!vb) {
            s.request_quit();
            return;
        }
        vb_ = vb.value();
        auto ib = dev->create_buffer(ibd);
        if (!ib) {
            s.request_quit();
            return;
        }
        ib_ = ib.value();
        auto t1 = dev->upload_buffer_async(
            vb_, 0U,
            std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(verts.data()), vbd.size));
        auto t2 = dev->upload_buffer_async(
            ib_, 0U,
            std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(indices.data()), ibd.size));
        if (t1.ok()) {
            dev->wait_token(t1.value());
        }
        if (t2.ok()) {
            dev->wait_token(t2.value());
        }

        rhi::GraphicsPipelineDesc pd{};
        pd.vertex_spirv = vs.value().spirv;
        pd.fragment_spirv = fs.value().spirv;
        pd.vertex_entry = "vs_main";
        pd.fragment_entry = "fs_main";
        pd.vertex_bindings = {rhi::VertexBinding{0U, sizeof(CubeVertex), false}};
        pd.vertex_attributes = {
            rhi::VertexAttribute{0U, 0U, rhi::Format::RGB32Sfloat, 0U},
            rhi::VertexAttribute{1U, 0U, rhi::Format::RGB32Sfloat, 12U},
        };
        pd.color_formats = {rhi::Format::RGBA8Unorm};
        pd.depth_format = rhi::Format::D32Sfloat;
        pd.depth_test = true;
        pd.depth_write = true;
        pd.depth_compare = rhi::CompareOp::Greater;
        pd.cull_mode = rhi::CullMode::Back;
        pd.front_face = rhi::FrontFace::CounterClockwise;
        pd.push_constant_size = sizeof(CubePush);
        if (auto p = dev->create_graphics_pipeline(pd); p.ok()) {
            pipeline_ = p.value();
        } else {
            s.logger().error("phase2", p.error().message);
            s.request_quit();
        }
    }

    void on_fixed_update(app::EngineServices&, double fixed_dt) override {
        angle_ += static_cast<float>(fixed_dt) * 0.9f;
    }

    void on_render(app::EngineServices& s, render::RenderGraph& rg,
                   rhi::TextureHandle backbuffer) override {
        if (!pipeline_.is_valid()) {
            return;
        }
        if (s.render_width() > 0U && s.render_height() > 0U) {
            width_ = s.render_width();
            height_ = s.render_height();
        }
        const CubePush pc = make_push_constants();
        rhi::TextureDesc col_d{};
        col_d.width = width_;
        col_d.height = height_;
        col_d.format = rhi::Format::RGBA8Unorm;
        col_d.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::TransferSrc;
        rhi::TextureDesc dep_d{};
        dep_d.width = width_;
        dep_d.height = height_;
        dep_d.format = rhi::Format::D32Sfloat;
        dep_d.usage = rhi::TextureUsage::DepthStencilAttachment;

        rg.add_pass(
            "LitCubePass", rhi::QueueType::Graphics,
            [this, col_d, dep_d, backbuffer](render::RGPassBuilder& b) {
                color_rt_ =
                    b.write(b.create_texture(col_d), render::RGResourceUsage::ColorAttachment);
                depth_rt_ =
                    b.write(b.create_texture(dep_d), render::RGResourceUsage::DepthStencilWrite);
                if (!backbuffer.is_valid()) {
                    b.mark_side_effect();
                }
            },
            [this, pc](rhi::ICommandList& cmd, const render::RGPassResources& res) {
                record_lit_cube_draw(cmd, res, pc);
            });

        if (backbuffer.is_valid()) {
            const auto bb_desc = s.rhi()->texture_desc(backbuffer);
            if (!bb_desc || !rhi::has_flag(bb_desc->usage, rhi::TextureUsage::TransferDst)) {
                s.logger().error("lit_cube",
                                 "Swapchain lacks TransferDst usage required for PresentBlitPass");
                s.request_quit();
                return;
            }
            const auto bb = rg.import_texture(backbuffer, *bb_desc, rhi::BarrierLayout::Undefined,
                                              rhi::BarrierLayout::PresentSrc);
            const auto color_handle = color_rt_;
            rg.add_pass(
                "PresentBlitPass", rhi::QueueType::Graphics,
                [color_handle, bb](render::RGPassBuilder& b) {
                    b.read(color_handle, render::RGResourceUsage::TransferSrc);
                    (void)b.write(bb, render::RGResourceUsage::TransferDst);
                },
                [color_handle, bb](rhi::ICommandList& cmd, const render::RGPassResources& res) {
                    cmd.blit_texture(res.texture(color_handle), res.texture(bb),
                                     rhi::Filter::Linear);
                });
        }

        if (const auto* shot = s.pending_screenshot()) {
            const std::string pass = (shot->pass_name.empty() || shot->pass_name == "final")
                                         ? "LitCubePass"
                                         : shot->pass_name;
            rg.request_capture(pass, color_rt_, shot->output_png_path);
        }
    }

    void on_shutdown(app::EngineServices& s) override {
        if (auto* dev = s.rhi()) {
            dev->wait_idle();
            if (pipeline_.is_valid()) {
                dev->destroy_pipeline(pipeline_);
            }
            if (ib_.is_valid()) {
                dev->destroy_buffer(ib_);
            }
            if (vb_.is_valid()) {
                dev->destroy_buffer(vb_);
            }
        }
    }

private:
    [[nodiscard]] CubePush make_push_constants() const noexcept {
        const math::Quat qy = math::Quat::from_axis_angle({0.0f, 1.0f, 0.0f}, angle_ + 0.5f);
        const math::Quat qx = math::Quat::from_axis_angle({1.0f, 0.0f, 0.0f}, 0.35f);
        const math::Mat4 model = math::Mat4::from_quat(qy * qx);
        const math::Mat4 view =
            math::Mat4::look_at_rh({0.0f, 0.4f, 4.0f}, {0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
        const float aspect = static_cast<float>(width_) / static_cast<float>(height_);
        const math::Mat4 proj =
            math::Mat4::perspective_reverse_z_rh(math::kPi / 3.0f, aspect, 0.1f, 100.0f);
        const math::Mat4 mvp = proj * view * model;

        CubePush pc{};
        std::memcpy(pc.mvp, &mvp.cols[0].x, sizeof(pc.mvp));
        const math::Vec3 ldir = math::normalize(math::Vec3{0.6f, 0.8f, 0.5f});
        pc.light_dir[0] = ldir.x;
        pc.light_dir[1] = ldir.y;
        pc.light_dir[2] = ldir.z;
        pc.base_color[0] = 0.25f;
        pc.base_color[1] = 0.62f;
        pc.base_color[2] = 0.92f;
        pc.base_color[3] = 1.0f;
        return pc;
    }

    void record_lit_cube_draw(rhi::ICommandList& cmd, const render::RGPassResources& res,
                              const CubePush& pc) const {
        rhi::RenderingInfo ri{};
        ri.width = width_;
        ri.height = height_;
        ri.color_attachments.push_back(rhi::ColorAttachmentDesc{
            .texture = res.texture(color_rt_),
            .load_op = rhi::LoadOp::Clear,
            .store_op = rhi::StoreOp::Store,
            .clear_color = {0.06f, 0.08f, 0.13f, 1.0f},
        });
        ri.depth_attachment = rhi::DepthAttachmentDesc{
            .texture = res.texture(depth_rt_),
            .load_op = rhi::LoadOp::Clear,
            .store_op = rhi::StoreOp::DontCare,
            .clear_depth = 0.0f,
        };
        cmd.begin_rendering(ri);
        cmd.set_viewport(
            {0.0f, 0.0f, static_cast<float>(width_), static_cast<float>(height_), 0.0f, 1.0f});
        cmd.set_scissor({0, 0, width_, height_});
        cmd.bind_pipeline(pipeline_);
        cmd.push_constants(
            rhi::ShaderStage::All, 0U,
            std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&pc), sizeof(pc)));
        cmd.bind_vertex_buffer(0U, vb_, 0U);
        cmd.bind_index_buffer(ib_, false, 0U);
        cmd.draw_indexed(index_count_, 1U, 0U, 0, 0U);
        cmd.end_rendering();
    }

    uint32_t width_ = 160U;
    uint32_t height_ = 160U;
    float angle_ = 0.0f;
    uint32_t index_count_ = 0U;
    rhi::BufferHandle vb_{};
    rhi::BufferHandle ib_{};
    rhi::PipelineHandle pipeline_{};
    render::RGTextureHandle color_rt_{};
    render::RGTextureHandle depth_rt_{};
};

} // namespace

int main(int argc, char** argv) {
    app::AppConfig cfg{};
    cfg.title = "AstralEngine v4 — Phase 2 Lit Cube";
    cfg.scene_name = "phase2_lit_cube";
    cfg.enable_gpu = true;
    cfg.width = 640U;
    cfg.height = 480U;
    if (auto r = app::parse_cli_args(argc, argv, cfg); !r) {
        std::cerr << r.error().message << "\n";
        return 1;
    }
    app::App application(cfg);
    Phase2LitCubeGame game(cfg.width, cfg.height);
    return application.run(game);
}
