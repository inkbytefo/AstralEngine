#include "physics_world_impl.hpp"

#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <algorithm>
#include <cmath>

namespace astral::physics {

namespace {

[[nodiscard]] bool is_finite_pos(float v) noexcept {
    return std::isfinite(v) && v > 0.0f;
}

[[nodiscard]] core::Result<JPH::RefConst<JPH::Shape>>
wrap_shape_result(const JPH::Shape::ShapeResult& res) {
    if (res.HasError()) {
        return core::Error::make(core::ErrorCode::ValidationFailed, res.GetError().c_str());
    }
    return JPH::RefConst<JPH::Shape>(res.Get());
}

[[nodiscard]] core::Result<JPH::RefConst<JPH::Shape>> build_convex_hull(const ShapeDesc& desc,
                                                                        float cr) {
    if (desc.vertices.size() < 4U) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "ConvexHull requires at least 4 vertices");
    }
    JPH::Array<JPH::Vec3> pts;
    pts.reserve(desc.vertices.size());
    for (const auto& v : desc.vertices) {
        if (!detail::is_finite_vec3(v)) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "ConvexHull vertices must be finite");
        }
        pts.push_back(detail::to_jph(v));
    }
    JPH::ConvexHullShapeSettings s(pts, cr);
    s.SetDensity(desc.density);
    return wrap_shape_result(s.Create());
}

[[nodiscard]] core::Result<JPH::RefConst<JPH::Shape>> build_mesh_shape(const ShapeDesc& desc) {
    if (desc.vertices.size() < 3U || desc.indices.size() < 3U || (desc.indices.size() % 3U) != 0U) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Mesh shape requires valid triangle vertex/index arrays");
    }
    JPH::VertexList jverts;
    jverts.reserve(desc.vertices.size());
    for (const auto& v : desc.vertices) {
        if (!detail::is_finite_vec3(v)) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Mesh vertices must be finite");
        }
        jverts.push_back(JPH::Float3(v.x, v.y, v.z));
    }
    JPH::IndexedTriangleList jtris;
    jtris.reserve(desc.indices.size() / 3U);
    for (size_t i = 0U; i < desc.indices.size(); i += 3U) {
        const uint32_t i0 = desc.indices[i + 0U];
        const uint32_t i1 = desc.indices[i + 1U];
        const uint32_t i2 = desc.indices[i + 2U];
        if (i0 >= desc.vertices.size() || i1 >= desc.vertices.size() ||
            i2 >= desc.vertices.size()) {
            return core::Error::make(core::ErrorCode::ValidationFailed,
                                     "Mesh shape index out of bounds");
        }
        jtris.push_back(JPH::IndexedTriangle(i0, i1, i2));
    }
    JPH::MeshShapeSettings s(std::move(jverts), std::move(jtris));
    return wrap_shape_result(s.Create());
}

[[nodiscard]] core::Result<JPH::RefConst<JPH::Shape>> build_jolt_shape(const ShapeDesc& desc) {
    if (!is_finite_pos(desc.density) || !std::isfinite(desc.convex_radius) ||
        desc.convex_radius < 0.0f) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Shape density must be > 0 and convex_radius must be finite >= 0");
    }
    const float cr = desc.convex_radius;

    switch (desc.type) {
    case ShapeType::Box: {
        if (!is_finite_pos(desc.half_extents.x) || !is_finite_pos(desc.half_extents.y) ||
            !is_finite_pos(desc.half_extents.z)) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Box half_extents must be finite and > 0");
        }
        const float min_h =
            std::min({desc.half_extents.x, desc.half_extents.y, desc.half_extents.z});
        JPH::BoxShapeSettings s(detail::to_jph(desc.half_extents), std::min(cr, min_h * 0.5f));
        s.SetDensity(desc.density);
        return wrap_shape_result(s.Create());
    }
    case ShapeType::Sphere: {
        if (!is_finite_pos(desc.radius)) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Sphere radius must be finite and > 0");
        }
        JPH::SphereShapeSettings s(desc.radius);
        s.SetDensity(desc.density);
        return wrap_shape_result(s.Create());
    }
    case ShapeType::Capsule: {
        if (!is_finite_pos(desc.radius) || !is_finite_pos(desc.half_height)) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Capsule radius and half_height must be > 0");
        }
        JPH::CapsuleShapeSettings s(desc.half_height, desc.radius);
        s.SetDensity(desc.density);
        return wrap_shape_result(s.Create());
    }
    case ShapeType::Cylinder: {
        if (!is_finite_pos(desc.radius) || !is_finite_pos(desc.half_height)) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Cylinder radius and half_height must be > 0");
        }
        const float safe_cr = std::min(cr, std::min(desc.radius, desc.half_height) * 0.5f);
        JPH::CylinderShapeSettings s(desc.half_height, desc.radius, safe_cr);
        s.SetDensity(desc.density);
        return wrap_shape_result(s.Create());
    }
    case ShapeType::ConvexHull:
        return build_convex_hull(desc, cr);
    case ShapeType::Mesh:
        return build_mesh_shape(desc);
    }
    return core::Error::make(core::ErrorCode::InvalidArgument, "Unknown ShapeType");
}

} // namespace

core::Result<ShapeHandle> PhysicsWorld::create_shape(const ShapeDesc& desc) {
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    auto built = build_jolt_shape(desc);
    if (!built) {
        return built.error();
    }
    return impl_->shapes.emplace(ShapeRecord{std::move(built.value()), desc.type});
}

void PhysicsWorld::destroy_shape(ShapeHandle handle) {
    if (!impl_) {
        return;
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (impl_->initialized) {
        (void)impl_->shapes.destroy(handle);
    }
}

bool PhysicsWorld::shape_exists(ShapeHandle handle) const noexcept {
    if (!impl_) {
        return false;
    }
    std::shared_lock lock(impl_->rw_mutex);
    return impl_->initialized && impl_->shapes.get(handle) != nullptr;
}

} // namespace astral::physics
