#pragma once

#include "astral/assets/types.hpp"
#include "astral/core/math.hpp"
#include "astral/core/result.hpp"
#include "astral/render/render_scene.hpp"

#include <vector>

namespace astral::app {

struct UploadedSceneHandles {
    std::vector<render::TextureProxyHandle> textures;
    std::vector<render::MaterialProxyHandle> materials;
    std::vector<render::MeshProxyHandle> meshes;
    std::vector<render::LightProxyHandle> lights;
    std::vector<render::RenderObjectHandle> objects;
};

// Layer 3 bridge converting CPU asset types (modules/assets) into GPU render proxies
// (modules/render). Validates indices/submeshes before GPU allocation.
[[nodiscard]] core::Result<render::MeshProxyHandle>
upload_mesh_to_scene(render::RenderScene& scene, const assets::MeshData& mesh);

// Uploads TextureData to RenderScene, optionally overriding sRGB vs linear interpretation.
[[nodiscard]] core::Result<render::TextureProxyHandle>
upload_texture_to_scene(render::RenderScene& scene, const assets::TextureData& tex);

[[nodiscard]] render::MaterialDesc
convert_material_desc(const assets::MaterialData& mat,
                      const std::vector<render::TextureProxyHandle>& color_textures,
                      const std::vector<render::TextureProxyHandle>& linear_textures = {});

// Transactionally uploads an imported glTF 2.0 SceneAssetData (textures with per-slot sRGB/linear
// formats, materials, multi-submesh meshes, node hierarchy, and punctual lights) under
// `root_transform`. On any validation or GPU error, rolls back all handles created by this call.
[[nodiscard]] core::Result<UploadedSceneHandles>
upload_scene_asset(render::RenderScene& scene, const assets::SceneAssetData& asset,
                   const math::Mat4& root_transform = math::Mat4::identity());

} // namespace astral::app
