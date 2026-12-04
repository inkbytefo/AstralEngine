#include "reflect_property_ops.hpp"

#include <cstddef>
#include <cstring>
#include <new>

namespace astral::editor_core::detail {

namespace {

[[nodiscard]] bool step_vec_sub_field(ResolvedField& rf, std::string_view seg) noexcept {
    auto set_f = [&](float* fp) noexcept {
        rf.kind = core::FieldKind::Float;
        rf.field_type_id = 0U;
        rf.size = sizeof(float);
        rf.ptr = fp;
        return true;
    };
    if (rf.kind == core::FieldKind::Vec2) {
        auto* v = static_cast<math::Vec2*>(rf.ptr);
        return (seg == "x") ? set_f(&v->x) : ((seg == "y") ? set_f(&v->y) : false);
    }
    if (rf.kind == core::FieldKind::Vec3) {
        auto* v = static_cast<math::Vec3*>(rf.ptr);
        if (seg == "x") {
            return set_f(&v->x);
        }
        return (seg == "y") ? set_f(&v->y) : ((seg == "z") ? set_f(&v->z) : false);
    }
    if (rf.kind == core::FieldKind::Vec4) {
        auto* v = static_cast<math::Vec4*>(rf.ptr);
        if (seg == "x") {
            return set_f(&v->x);
        }
        if (seg == "y") {
            return set_f(&v->y);
        }
        return (seg == "z") ? set_f(&v->z) : ((seg == "w") ? set_f(&v->w) : false);
    }
    if (rf.kind == core::FieldKind::Quat) {
        auto* q = static_cast<math::Quat*>(rf.ptr);
        if (seg == "x") {
            return set_f(&q->x);
        }
        if (seg == "y") {
            return set_f(&q->y);
        }
        return (seg == "z") ? set_f(&q->z) : ((seg == "w") ? set_f(&q->w) : false);
    }
    if (rf.kind == core::FieldKind::Color) {
        auto* c = static_cast<math::Color*>(rf.ptr);
        if (seg == "r") {
            return set_f(&c->r);
        }
        if (seg == "g") {
            return set_f(&c->g);
        }
        return (seg == "b") ? set_f(&c->b) : ((seg == "a") ? set_f(&c->a) : false);
    }
    return false;
}

[[nodiscard]] bool step_sub_field(ResolvedField& rf, std::string_view seg,
                                  const core::TypeRegistry& reg) {
    if (step_vec_sub_field(rf, seg)) {
        return true;
    }
    if (rf.kind == core::FieldKind::Transform) {
        auto* tr = static_cast<math::Transform*>(rf.ptr);
        if (seg == "position" || seg == "scale") {
            rf.kind = core::FieldKind::Vec3;
            rf.size = sizeof(math::Vec3);
            rf.ptr = (seg == "position") ? &tr->position : &tr->scale;
            return true;
        }
        if (seg == "rotation") {
            rf.kind = core::FieldKind::Quat;
            rf.size = sizeof(math::Quat);
            rf.ptr = &tr->rotation;
            return true;
        }
        return false;
    }
    if (rf.kind == core::FieldKind::Struct) {
        const core::TypeDescriptor* nested = reg.find(rf.field_type_id);
        const core::FieldDesc* fd = nested ? nested->find_field(seg) : nullptr;
        if (!fd) {
            return false;
        }
        rf.kind = fd->kind;
        rf.field_type_id = fd->field_type_id;
        rf.attr = fd->attr;
        rf.size = fd->size;
        rf.is_signed_enum = fd->is_signed_enum;
        rf.read_only =
            rf.read_only || core::has_flag(fd->attr.flags, core::FieldAttrFlags::ReadOnly);
        rf.ptr = static_cast<unsigned char*>(rf.ptr) + fd->offset;
        return true;
    }
    return false;
}

[[nodiscard]] core::Result<ResolvedField> resolve_field_path(const core::TypeDescriptor& root_td,
                                                             void* root_ptr, std::string_view path,
                                                             const core::TypeRegistry& reg) {
    ResolvedField rf{};
    rf.kind = core::FieldKind::Struct;
    rf.field_type_id = root_td.id;
    rf.size = root_td.size;
    rf.ptr = root_ptr;
    if (path.empty() || path == ".") {
        return rf;
    }
    size_t pos = 0U;
    while (pos <= path.size()) {
        const size_t dot = path.find('.', pos);
        const std::string_view seg =
            dot == std::string_view::npos ? path.substr(pos) : path.substr(pos, dot - pos);
        if (seg.empty() || !step_sub_field(rf, seg, reg)) {
            return core::Error::make(core::ErrorCode::NotFound,
                                     "Unknown property path: " + std::string(path));
        }
        if (dot == std::string_view::npos) {
            break;
        }
        pos = dot + 1U;
    }
    return rf;
}

// RAII staging buffer so rejected partial/nested edits never mutate live ECS component bytes.
class StagedComponent {
public:
    StagedComponent(const core::TypeDescriptor& td, const void* src) : td_(td) {
        if (td_.size == 0U || !src) {
            return;
        }
        const size_t align = td_.alignment > 0U ? td_.alignment : alignof(std::max_align_t);
        buf_ = ::operator new(td_.size, std::align_val_t{align});
        if (td_.is_trivially_relocatable || !td_.vtable.copy_construct) {
            std::memcpy(buf_, src, td_.size);
        } else {
            td_.vtable.copy_construct(buf_, src);
        }
    }

    ~StagedComponent() {
        if (!buf_) {
            return;
        }
        if (!td_.is_trivially_relocatable && td_.vtable.destruct) {
            td_.vtable.destruct(buf_);
        }
        const size_t align = td_.alignment > 0U ? td_.alignment : alignof(std::max_align_t);
        ::operator delete(buf_, std::align_val_t{align});
    }

    StagedComponent(const StagedComponent&) = delete;
    StagedComponent& operator=(const StagedComponent&) = delete;

    [[nodiscard]] void* data() noexcept { return buf_ ? buf_ : &tag_byte_; }

    void commit_to(void* dst) noexcept {
        if (!buf_ || td_.size == 0U || !dst) {
            return;
        }
        if (td_.is_trivially_relocatable || !td_.vtable.copy_construct) {
            std::memcpy(dst, buf_, td_.size);
        } else {
            if (td_.vtable.destruct) {
                td_.vtable.destruct(dst);
            }
            if (td_.vtable.move_construct) {
                td_.vtable.move_construct(dst, buf_);
            } else {
                td_.vtable.copy_construct(dst, buf_);
            }
        }
    }

private:
    const core::TypeDescriptor& td_;
    void* buf_ = nullptr;
    uint8_t tag_byte_ = 0U;
};

} // namespace

core::Result<void> write_field_path_inplace(const core::TypeDescriptor& td, void* instance,
                                            std::string_view field_path,
                                            const core::JsonValue& new_value,
                                            const core::TypeRegistry& registry,
                                            PropertyWriteMode mode) {
    if (!instance) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Null component instance");
    }
    auto resolved = resolve_field_path(td, instance, field_path, registry);
    if (!resolved) {
        return resolved.error();
    }
    return write_resolved_from_json_inplace(resolved.value(), new_value, registry, mode);
}

core::Result<void> write_component_from_json(const core::TypeDescriptor& td, void* instance,
                                             const core::JsonValue& json,
                                             const core::TypeRegistry& registry,
                                             PropertyWriteMode mode) {
    if (!instance || !json.is_object()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Component JSON must be an object");
    }
    const auto* obj = json.as_object();
    if (!obj || obj->empty()) {
        return core::Result<void>::success();
    }
    StagedComponent staged(td, instance);
    for (const auto& [k, v] : *obj) {
        if (auto r = write_field_path_inplace(td, staged.data(), k, v, registry, mode); !r) {
            return r.error();
        }
    }
    staged.commit_to(instance);
    return core::Result<void>::success();
}

core::Result<core::JsonValue> read_field_path_to_json(const core::TypeDescriptor& td,
                                                      const void* instance,
                                                      std::string_view field_path,
                                                      const core::TypeRegistry& registry) {
    if (!instance) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Null component instance");
    }
    auto resolved = resolve_field_path(td, const_cast<void*>(instance), field_path, registry);
    if (!resolved) {
        return resolved.error();
    }
    return read_resolved_to_json(resolved.value(), registry);
}

core::Result<void> write_field_path_from_json(const core::TypeDescriptor& td, void* instance,
                                              std::string_view field_path,
                                              const core::JsonValue& new_value,
                                              const core::TypeRegistry& registry,
                                              PropertyWriteMode mode) {
    if (!instance) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Null component instance");
    }
    StagedComponent staged(td, instance);
    if (auto r = write_field_path_inplace(td, staged.data(), field_path, new_value, registry, mode);
        !r) {
        return r.error();
    }
    staged.commit_to(instance);
    return core::Result<void>::success();
}

} // namespace astral::editor_core::detail
