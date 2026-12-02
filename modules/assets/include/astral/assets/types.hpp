#pragma once

#include "astral/core/asset_id.hpp"
#include "astral/core/math.hpp"
#include "astral/core/math_geom.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace astral::assets {

struct MeshVertex {
    math::Vec3 position{0.0f, 0.0f, 0.0f};
    math::Vec3 normal{0.0f, 1.0f, 0.0f};
    math::Vec4 tangent{1.0f, 0.0f, 0.0f, 1.0f}; // xyz = tangent, w = handedness (+1 / -1)
    math::Vec2 uv{0.0f, 0.0f};
};

struct Submesh {
    uint32_t first_index = 0U;
    uint32_t index_count = 0U;
    int32_t material_index = -1;
    math::AABB bounds{};
};

struct MeshData {
    std::string name;
    std::vector<MeshVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<Submesh> submeshes;
    math::AABB bounds{};
};

enum class AlphaMode : uint8_t {
    Opaque = 0,
    Mask = 1,
    Blend = 2,
};

struct MaterialData {
    std::string name;
    math::Vec4 base_color_factor{1.0f, 1.0f, 1.0f, 1.0f};
    float metallic_factor = 0.0f;
    float roughness_factor = 0.5f;
    math::Vec3 emissive_factor{0.0f, 0.0f, 0.0f};
    float emissive_strength = 1.0f;
    float clearcoat_factor = 0.0f;
    float clearcoat_roughness = 0.0f;
    float ior = 1.5f;
    float alpha_cutoff = 0.5f;
    AlphaMode alpha_mode = AlphaMode::Opaque;
    bool double_sided = false;
    int32_t base_color_texture = -1;
    int32_t metallic_roughness_texture = -1;
    int32_t normal_texture = -1;
    int32_t occlusion_texture = -1;
    int32_t emissive_texture = -1;
};

enum class TexturePixelFormat : uint8_t {
    RGBA8Unorm = 0,
    RGBA8Srgb = 1,
    RGBA32Sfloat = 2,
};

struct TextureData {
    std::string name;
    uint32_t width = 0U;
    uint32_t height = 0U;
    TexturePixelFormat format = TexturePixelFormat::RGBA8Srgb;
    std::vector<uint8_t> bytes; // RGBA8 (4 B/px) or RGBA32F (16 B/px)

    [[nodiscard]] size_t bytes_per_pixel() const noexcept {
        return format == TexturePixelFormat::RGBA32Sfloat ? 16U : 4U;
    }
    [[nodiscard]] bool valid() const noexcept {
        return width > 0U && height > 0U &&
               bytes.size() == static_cast<size_t>(width) * height * bytes_per_pixel();
    }
};

enum class SceneLightType : uint8_t {
    Directional = 0,
    Point = 1,
    Spot = 2,
};

struct SceneLightData {
    std::string name;
    SceneLightType type = SceneLightType::Point;
    math::Vec3 color{1.0f, 1.0f, 1.0f};
    float intensity = 1.0f;
    float range = 0.0f;
    float inner_cone_rad = 0.0f;
    float outer_cone_rad = 0.785398f;
};

struct SceneCameraData {
    std::string name;
    float fov_y_rad = 0.785398f;
    float near_plane = 0.1f;
    float far_plane = 500.0f;
    bool is_orthographic = false;
};

struct SceneNodeData {
    std::string name;
    int32_t parent_index = -1;
    math::Transform local_transform = math::Transform::identity();
    int32_t mesh_index = -1;
    int32_t light_index = -1;
    int32_t camera_index = -1;
};

struct SceneAssetData {
    std::string name;
    std::vector<MeshData> meshes;
    std::vector<MaterialData> materials;
    std::vector<TextureData> textures;
    std::vector<SceneLightData> lights;
    std::vector<SceneCameraData> cameras;
    std::vector<SceneNodeData> nodes;
};

} // namespace astral::assets
