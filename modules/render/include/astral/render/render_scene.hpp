#pragma once

#include "astral/core/handle.hpp"
#include "astral/core/math.hpp"
#include "astral/core/math_geom.hpp"
#include "astral/core/result.hpp"
#include "astral/rhi/device.hpp"
#include "astral/rhi/types.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace astral::render {

struct MeshProxyTag {};
struct MaterialProxyTag {};
struct LightProxyTag {};
struct TextureProxyTag {};
struct RenderObjectTag {};

using MeshProxyHandle = core::Handle<MeshProxyTag>;
using MaterialProxyHandle = core::Handle<MaterialProxyTag>;
using LightProxyHandle = core::Handle<LightProxyTag>;
using TextureProxyHandle = core::Handle<TextureProxyTag>;
using RenderObjectHandle = core::Handle<RenderObjectTag>;

// Interleaved PBR vertex format (48 bytes — exact match with assets::MeshVertex).
struct RenderVertex {
    float position[3]{0.0f, 0.0f, 0.0f};
    float normal[3]{0.0f, 1.0f, 0.0f};
    float tangent[4]{1.0f, 0.0f, 0.0f, 1.0f};
    float uv[2]{0.0f, 0.0f};
};
static_assert(sizeof(RenderVertex) == 48U);

struct MeshUploadDesc {
    std::span<const RenderVertex> vertices;
    std::span<const uint32_t> indices;
    math::AABB bounds{};
    std::string debug_name;
};

struct TextureUploadDesc {
    uint32_t width = 0U;
    uint32_t height = 0U;
    rhi::Format format = rhi::Format::RGBA8Srgb;
    std::span<const uint8_t> pixels;
    std::string debug_name;
};

enum class AlphaMode : uint8_t {
    Opaque = 0,
    Mask = 1,
    Blend = 2,
};

struct MaterialDesc {
    math::Vec4 base_color_factor{1.0f, 1.0f, 1.0f, 1.0f};
    math::Vec3 emissive_factor{0.0f, 0.0f, 0.0f};
    float emissive_strength = 1.0f;
    float metallic_factor = 0.0f;
    float roughness_factor = 0.5f;
    float clearcoat_factor = 0.0f;
    float clearcoat_roughness = 0.08f;
    float ior = 1.5f;
    float alpha_cutoff = 0.5f;
    AlphaMode alpha_mode = AlphaMode::Opaque;
    bool double_sided = false;
    TextureProxyHandle base_color_tex{};
    TextureProxyHandle normal_tex{};
    TextureProxyHandle metallic_roughness_tex{};
    TextureProxyHandle occlusion_tex{};
    TextureProxyHandle emissive_tex{};
    std::string debug_name;
};

enum class LightType : uint8_t {
    Directional = 0,
    Point = 1,
    Spot = 2,
};

struct LightDesc {
    LightType type = LightType::Point;
    math::Vec3 position{0.0f, 2.0f, 0.0f};
    math::Vec3 direction{0.0f, -1.0f, 0.0f};
    math::Vec3 color{1.0f, 1.0f, 1.0f};
    float intensity = 10.0f;
    float range = 20.0f;
    float inner_cone_rad = 0.35f;
    float outer_cone_rad = 0.65f;
    bool cast_shadows = false;
    float shadow_bias = 0.0008f;
    float normal_bias = 0.015f;
};

struct RenderObjectDesc {
    MeshProxyHandle mesh{};
    MaterialProxyHandle material{};
    math::Mat4 world_matrix = math::Mat4::identity();
    bool cast_shadows = true;
    bool visible = true;
};

struct RenderCamera {
    math::Vec3 position{0.0f, 1.5f, 4.0f};
    math::Mat4 view = math::Mat4::identity();
    math::Mat4 projection = math::Mat4::identity();
    math::Mat4 view_projection = math::Mat4::identity();
    math::Mat4 inv_view_projection = math::Mat4::identity();
    math::Mat4 inv_projection = math::Mat4::identity();
    float near_plane = 0.05f;
    float far_plane = 200.0f;
    float fov_y_rad = math::radians(50.0f);
    float aspect = 16.0f / 9.0f;

    [[nodiscard]] static RenderCamera from_look_at(math::Vec3 eye, math::Vec3 target, math::Vec3 up,
                                                   float fov_y_rad, float aspect,
                                                   float near_plane = 0.05f,
                                                   float far_plane = 200.0f) noexcept;
};

struct EnvironmentDesc {
    TextureProxyHandle hdri_texture{};
    math::Vec3 sky_zenith{0.18f, 0.34f, 0.65f};
    math::Vec3 sky_horizon{0.62f, 0.68f, 0.78f};
    math::Vec3 ground_color{0.08f, 0.07f, 0.06f};
    float intensity = 1.0f;
    float rotation_rad = 0.0f;
};

enum class TonemapMode : uint8_t {
    AgX = 0,
    ACES = 1,
    PbrNeutral = 2,
};

struct PbrRenderSettings {
    TonemapMode tonemap = TonemapMode::AgX;
    float exposure_ev100 = 0.0f;
    bool enable_shadows = true;
    bool enable_gtao = true;
    bool enable_bloom = true;
    bool enable_skybox = true;
    bool enable_ibl = true;
    float gtao_radius = 0.55f;
    float gtao_intensity = 1.0f;
    float bloom_intensity = 0.08f;
    float bloom_threshold = 1.0f;
    uint32_t shadow_atlas_size = 2048U;
};

struct GpuMeshProxy {
    rhi::BufferHandle vertex_buffer;
    rhi::BufferHandle index_buffer;
    uint32_t vertex_count = 0U;
    uint32_t index_count = 0U;
    math::AABB bounds{};
};

struct GpuTextureProxy {
    rhi::TextureHandle texture;
    uint32_t width = 0U;
    uint32_t height = 0U;
    rhi::Format format = rhi::Format::Undefined;
};

// Decoupled GPU-ready proxy world (ADR-008 Section 2.1 — zero dependency on world/ECS).
class RenderScene {
public:
    explicit RenderScene(rhi::IDevice& device) noexcept : device_(device) {}
    ~RenderScene() { clear(); }

    RenderScene(const RenderScene&) = delete;
    RenderScene& operator=(const RenderScene&) = delete;

    [[nodiscard]] core::Result<MeshProxyHandle> create_mesh(const MeshUploadDesc& desc);
    void destroy_mesh(MeshProxyHandle handle);

    [[nodiscard]] core::Result<TextureProxyHandle> create_texture(const TextureUploadDesc& desc);
    void destroy_texture(TextureProxyHandle handle);

    [[nodiscard]] MaterialProxyHandle create_material(const MaterialDesc& desc);
    void update_material(MaterialProxyHandle handle, const MaterialDesc& desc);
    void destroy_material(MaterialProxyHandle handle);

    [[nodiscard]] LightProxyHandle create_light(const LightDesc& desc);
    void update_light(LightProxyHandle handle, const LightDesc& desc);
    void destroy_light(LightProxyHandle handle);

    [[nodiscard]] RenderObjectHandle create_object(const RenderObjectDesc& desc);
    void update_object_transform(RenderObjectHandle handle, const math::Mat4& world_matrix);
    void update_object(RenderObjectHandle handle, const RenderObjectDesc& desc);
    void destroy_object(RenderObjectHandle handle);

    void set_environment(const EnvironmentDesc& env) noexcept;
    [[nodiscard]] const EnvironmentDesc& environment() const noexcept { return environment_; }
    [[nodiscard]] uint64_t environment_generation() const noexcept { return env_generation_; }

    [[nodiscard]] const GpuMeshProxy* get_mesh(MeshProxyHandle handle) const noexcept;
    [[nodiscard]] const GpuTextureProxy* get_texture(TextureProxyHandle handle) const noexcept;
    [[nodiscard]] const MaterialDesc* get_material(MaterialProxyHandle handle) const noexcept;
    [[nodiscard]] const LightDesc* get_light(LightProxyHandle handle) const noexcept;
    [[nodiscard]] const RenderObjectDesc* get_object(RenderObjectHandle handle) const noexcept;

    [[nodiscard]] const core::HandlePool<MaterialDesc, MaterialProxyTag>&
    materials() const noexcept {
        return materials_;
    }
    [[nodiscard]] const core::HandlePool<LightDesc, LightProxyTag>& lights() const noexcept {
        return lights_;
    }
    [[nodiscard]] const core::HandlePool<RenderObjectDesc, RenderObjectTag>&
    objects() const noexcept {
        return objects_;
    }

    void clear() noexcept;

private:
    rhi::IDevice& device_;
    core::HandlePool<GpuMeshProxy, MeshProxyTag> meshes_;
    core::HandlePool<GpuTextureProxy, TextureProxyTag> textures_;
    core::HandlePool<MaterialDesc, MaterialProxyTag> materials_;
    core::HandlePool<LightDesc, LightProxyTag> lights_;
    core::HandlePool<RenderObjectDesc, RenderObjectTag> objects_;
    EnvironmentDesc environment_{};
    uint64_t env_generation_ = 1U;
};

} // namespace astral::render
