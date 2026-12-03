#include "astral/render/render_scene.hpp"

#include <cstring>

namespace astral::render {

RenderCamera RenderCamera::from_look_at(math::Vec3 eye, math::Vec3 target, math::Vec3 up,
                                        float fov_y_rad, float aspect, float near_plane,
                                        float far_plane) noexcept {
    RenderCamera cam{};
    cam.position = eye;
    cam.near_plane = near_plane;
    cam.far_plane = far_plane;
    cam.fov_y_rad = fov_y_rad;
    cam.aspect = aspect;
    cam.view = math::Mat4::look_at_rh(eye, target, up);
    cam.projection =
        math::Mat4::perspective_reverse_z_rh(fov_y_rad, aspect, near_plane, far_plane, true);
    cam.view_projection = cam.projection * cam.view;
    cam.inv_view_projection = cam.view_projection.inverse();
    cam.inv_projection = cam.projection.inverse();
    return cam;
}

core::Result<MeshProxyHandle> RenderScene::create_mesh(const MeshUploadDesc& desc) {
    if (desc.vertices.empty() || desc.indices.empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "MeshUploadDesc requires non-empty vertices and indices");
    }
    const uint64_t vb_bytes = desc.vertices.size() * sizeof(RenderVertex);
    const uint64_t ib_bytes = desc.indices.size() * sizeof(uint32_t);

    rhi::BufferDesc vb_desc{};
    vb_desc.size = vb_bytes;
    vb_desc.usage = rhi::BufferUsage::Vertex | rhi::BufferUsage::TransferDst;
    vb_desc.memory = rhi::MemoryUsage::GpuOnly;
    vb_desc.debug_name = desc.debug_name.empty() ? "MeshVB" : (desc.debug_name + "_VB");
    auto vb = device_.create_buffer(vb_desc);
    if (!vb) {
        return vb.error();
    }

    rhi::BufferDesc ib_desc{};
    ib_desc.size = ib_bytes;
    ib_desc.usage = rhi::BufferUsage::Index | rhi::BufferUsage::TransferDst;
    ib_desc.memory = rhi::MemoryUsage::GpuOnly;
    ib_desc.debug_name = desc.debug_name.empty() ? "MeshIB" : (desc.debug_name + "_IB");
    auto ib = device_.create_buffer(ib_desc);
    if (!ib) {
        device_.destroy_buffer(vb.value());
        return ib.error();
    }

    auto t1 = device_.upload_buffer_async(
        vb.value(), 0U,
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(desc.vertices.data()), vb_bytes));
    if (!t1) {
        device_.destroy_buffer(vb.value());
        device_.destroy_buffer(ib.value());
        return t1.error();
    }
    auto t2 = device_.upload_buffer_async(
        ib.value(), 0U,
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(desc.indices.data()), ib_bytes));
    if (!t2) {
        device_.wait_token(t1.value());
        device_.destroy_buffer(vb.value());
        device_.destroy_buffer(ib.value());
        return t2.error();
    }
    device_.wait_token(t1.value());
    device_.wait_token(t2.value());

    GpuMeshProxy proxy{};
    proxy.vertex_buffer = vb.value();
    proxy.index_buffer = ib.value();
    proxy.vertex_count = static_cast<uint32_t>(desc.vertices.size());
    proxy.index_count = static_cast<uint32_t>(desc.indices.size());
    proxy.bounds = desc.bounds;
    return meshes_.emplace(std::move(proxy));
}

void RenderScene::destroy_mesh(MeshProxyHandle handle) {
    if (auto* m = meshes_.get(handle)) {
        if (m->vertex_buffer.is_valid()) {
            device_.destroy_buffer(m->vertex_buffer);
        }
        if (m->index_buffer.is_valid()) {
            device_.destroy_buffer(m->index_buffer);
        }
    }
    (void)meshes_.destroy(handle);
}

core::Result<TextureProxyHandle> RenderScene::create_texture(const TextureUploadDesc& desc) {
    const uint32_t bpp = rhi::format_bytes_per_pixel(desc.format);
    if (desc.width == 0U || desc.height == 0U || bpp == 0U) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid TextureUploadDesc");
    }
    const size_t expected = static_cast<size_t>(desc.width) * desc.height * bpp;
    if (desc.pixels.size() < expected) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Texture pixel buffer smaller than width*height*bpp");
    }
    rhi::TextureDesc td{};
    td.width = desc.width;
    td.height = desc.height;
    td.format = desc.format;
    td.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
    td.debug_name = desc.debug_name.empty() ? "SceneTexture" : desc.debug_name;
    auto tex = device_.create_texture(td);
    if (!tex) {
        return tex.error();
    }
    rhi::BufferTextureCopy region{};
    region.width = desc.width;
    region.height = desc.height;
    auto tok = device_.upload_texture_async(tex.value(), desc.pixels.subspan(0U, expected), region,
                                            rhi::BarrierLayout::ShaderReadOnly);
    if (!tok) {
        device_.destroy_texture(tex.value());
        return tok.error();
    }
    device_.wait_token(tok.value());

    GpuTextureProxy proxy{};
    proxy.texture = tex.value();
    proxy.width = desc.width;
    proxy.height = desc.height;
    proxy.format = desc.format;
    return textures_.emplace(std::move(proxy));
}

void RenderScene::destroy_texture(TextureProxyHandle handle) {
    if (auto* t = textures_.get(handle)) {
        if (t->texture.is_valid()) {
            device_.destroy_texture(t->texture);
        }
    }
    (void)textures_.destroy(handle);
}

MaterialProxyHandle RenderScene::create_material(const MaterialDesc& desc) {
    return materials_.emplace(desc);
}

void RenderScene::update_material(MaterialProxyHandle handle, const MaterialDesc& desc) {
    if (auto* m = materials_.get(handle)) {
        *m = desc;
    }
}

void RenderScene::destroy_material(MaterialProxyHandle handle) {
    (void)materials_.destroy(handle);
}

LightProxyHandle RenderScene::create_light(const LightDesc& desc) {
    return lights_.emplace(desc);
}

void RenderScene::update_light(LightProxyHandle handle, const LightDesc& desc) {
    if (auto* l = lights_.get(handle)) {
        *l = desc;
    }
}

void RenderScene::destroy_light(LightProxyHandle handle) {
    (void)lights_.destroy(handle);
}

RenderObjectHandle RenderScene::create_object(const RenderObjectDesc& desc) {
    return objects_.emplace(desc);
}

void RenderScene::update_object_transform(RenderObjectHandle handle,
                                          const math::Mat4& world_matrix) {
    if (auto* o = objects_.get(handle)) {
        o->world_matrix = world_matrix;
    }
}

void RenderScene::update_object(RenderObjectHandle handle, const RenderObjectDesc& desc) {
    if (auto* o = objects_.get(handle)) {
        *o = desc;
    }
}

void RenderScene::destroy_object(RenderObjectHandle handle) {
    (void)objects_.destroy(handle);
}

void RenderScene::set_environment(const EnvironmentDesc& env) noexcept {
    environment_ = env;
    ++env_generation_;
}

const GpuMeshProxy* RenderScene::get_mesh(MeshProxyHandle handle) const noexcept {
    return meshes_.get(handle);
}

const GpuTextureProxy* RenderScene::get_texture(TextureProxyHandle handle) const noexcept {
    return textures_.get(handle);
}

const MaterialDesc* RenderScene::get_material(MaterialProxyHandle handle) const noexcept {
    return materials_.get(handle);
}

const LightDesc* RenderScene::get_light(LightProxyHandle handle) const noexcept {
    return lights_.get(handle);
}

const RenderObjectDesc* RenderScene::get_object(RenderObjectHandle handle) const noexcept {
    return objects_.get(handle);
}

void RenderScene::clear() noexcept {
    std::vector<MeshProxyHandle> mesh_handles;
    meshes_.for_each([&](MeshProxyHandle h, GpuMeshProxy& m) {
        if (m.vertex_buffer.is_valid()) {
            device_.destroy_buffer(m.vertex_buffer);
        }
        if (m.index_buffer.is_valid()) {
            device_.destroy_buffer(m.index_buffer);
        }
        mesh_handles.push_back(h);
    });
    for (const auto h : mesh_handles) {
        (void)meshes_.destroy(h);
    }

    std::vector<TextureProxyHandle> tex_handles;
    textures_.for_each([&](TextureProxyHandle h, GpuTextureProxy& t) {
        if (t.texture.is_valid()) {
            device_.destroy_texture(t.texture);
        }
        tex_handles.push_back(h);
    });
    for (const auto h : tex_handles) {
        (void)textures_.destroy(h);
    }

    std::vector<MaterialProxyHandle> mat_handles;
    materials_.for_each([&](MaterialProxyHandle h, MaterialDesc&) { mat_handles.push_back(h); });
    for (const auto h : mat_handles) {
        (void)materials_.destroy(h);
    }
    std::vector<LightProxyHandle> light_handles;
    lights_.for_each([&](LightProxyHandle h, LightDesc&) { light_handles.push_back(h); });
    for (const auto h : light_handles) {
        (void)lights_.destroy(h);
    }
    std::vector<RenderObjectHandle> obj_handles;
    objects_.for_each([&](RenderObjectHandle h, RenderObjectDesc&) { obj_handles.push_back(h); });
    for (const auto h : obj_handles) {
        (void)objects_.destroy(h);
    }
}

} // namespace astral::render
