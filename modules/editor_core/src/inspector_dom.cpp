#include "astral/editor_core/inspector_dom.hpp"

#include "reflect_property_ops.hpp"

#include <algorithm>
#include <string>
#include <unordered_map>
#include <utility>

namespace astral::editor_core {

namespace {

[[nodiscard]] uint32_t append_node(InspectorDom& dom, PropertyNode node) {
    const uint32_t id = static_cast<uint32_t>(dom.nodes.size());
    node.id = id;
    if (node.parent_id != kInvalidNodeId && node.parent_id < dom.nodes.size()) {
        dom.nodes[node.parent_id].children.push_back(id);
    }
    dom.nodes.push_back(std::move(node));
    return id;
}

[[nodiscard]] core::JsonValue read_multi_value(const world::World& world,
                                               const core::TypeRegistry& reg,
                                               std::span<const world::Entity> entities,
                                               const core::TypeDescriptor& comp_td,
                                               std::string_view field_path, bool& out_mixed) {
    out_mixed = false;
    core::JsonValue first_val;
    for (size_t i = 0U; i < entities.size(); ++i) {
        const world::ComponentId cid = detail::find_verified_reflected_component_id(world, comp_td);
        const void* raw =
            (cid != world::kInvalidComponentId) ? world.get_raw(entities[i], cid) : nullptr;
        auto val = detail::read_field_path_to_json(comp_td, raw, field_path, reg);
        const core::JsonValue cur = val.ok() ? std::move(val.value()) : core::JsonValue(nullptr);
        if (i == 0U) {
            first_val = cur;
        } else if (cur != first_val) {
            out_mixed = true;
            return core::JsonValue(nullptr);
        }
    }
    return first_val;
}

void append_transform_children(const world::World& world, const core::TypeRegistry& reg,
                               std::span<const world::Entity> entities,
                               const core::TypeDescriptor& comp_td, uint32_t tf_id,
                               std::string_view prefix_path, std::string_view prefix_field,
                               const core::FieldAttr& parent_attr, InspectorDom& dom) {
    static constexpr const char* kNames[] = {"position", "rotation", "scale"};
    static constexpr core::FieldKind kKinds[] = {core::FieldKind::Vec3, core::FieldKind::Quat,
                                                 core::FieldKind::Vec3};
    for (size_t i = 0U; i < 3U; ++i) {
        PropertyNode sub{};
        sub.parent_id = tf_id;
        sub.component_name = std::string(comp_td.name);
        sub.field_path = std::string(prefix_field) + "." + kNames[i];
        sub.path = std::string(prefix_path) + "." + kNames[i];
        sub.label = kNames[i];
        sub.kind = kKinds[i];
        sub.attr = parent_attr;
        sub.value = read_multi_value(world, reg, entities, comp_td, sub.field_path, sub.mixed);
        (void)append_node(dom, std::move(sub));
    }
}

void append_struct_fields(const world::World& world, const core::TypeRegistry& reg,
                          std::span<const world::Entity> entities,
                          const core::TypeDescriptor& comp_td, const core::TypeDescriptor& cur_td,
                          uint32_t parent_id, std::string_view prefix_path,
                          std::string_view prefix_field, bool parent_ro, InspectorDom& dom) {
    for (const core::FieldDesc& fd : cur_td.fields) {
        const std::string field_path =
            prefix_field.empty() ? std::string(fd.name)
                                 : (std::string(prefix_field) + "." + std::string(fd.name));
        const std::string node_path = std::string(prefix_path) + "." + std::string(fd.name);
        const bool is_ro =
            parent_ro || core::has_flag(fd.attr.flags, core::FieldAttrFlags::ReadOnly);

        PropertyNode node{};
        node.parent_id = parent_id;
        node.component_name = std::string(comp_td.name);
        node.field_path = field_path;
        node.path = node_path;
        node.label = std::string(fd.name);
        node.kind = fd.kind;
        node.attr = fd.attr;
        if (is_ro && !core::has_flag(node.attr.flags, core::FieldAttrFlags::ReadOnly)) {
            node.attr.flags = node.attr.flags | core::FieldAttrFlags::ReadOnly;
        }
        if (fd.kind == core::FieldKind::Enum) {
            if (const core::TypeDescriptor* etd = reg.find(fd.field_type_id)) {
                for (const core::EnumEntry& e : etd->enum_entries) {
                    node.enum_names.emplace_back(e.name);
                }
            }
        }
        const core::TypeDescriptor* nested_td =
            (fd.kind == core::FieldKind::Struct) ? reg.find(fd.field_type_id) : nullptr;
        node.is_container = (fd.kind == core::FieldKind::Transform) || (nested_td != nullptr);
        if (!node.is_container) {
            node.value = read_multi_value(world, reg, entities, comp_td, field_path, node.mixed);
        }
        const core::FieldAttr sub_attr = node.attr;
        const uint32_t nid = append_node(dom, std::move(node));

        if (fd.kind == core::FieldKind::Transform) {
            append_transform_children(world, reg, entities, comp_td, nid, node_path, field_path,
                                      sub_attr, dom);
        } else if (nested_td != nullptr) {
            append_struct_fields(world, reg, entities, comp_td, *nested_td, nid, node_path,
                                 field_path, is_ro, dom);
        }
    }
}

[[nodiscard]] core::JsonValue attr_to_json(const core::FieldAttr& attr) {
    core::JsonValue::Object out;
    out.emplace("read_only",
                core::JsonValue(core::has_flag(attr.flags, core::FieldAttrFlags::ReadOnly)));
    out.emplace("color", core::JsonValue(core::has_flag(attr.flags, core::FieldAttrFlags::Color)));
    out.emplace("degrees",
                core::JsonValue(core::has_flag(attr.flags, core::FieldAttrFlags::Degrees)));
    out.emplace("asset_ref",
                core::JsonValue(core::has_flag(attr.flags, core::FieldAttrFlags::AssetRef)));
    if (core::has_flag(attr.flags, core::FieldAttrFlags::HasRange)) {
        out.emplace("min", core::JsonValue(attr.min_value));
        out.emplace("max", core::JsonValue(attr.max_value));
    }
    return core::JsonValue(std::move(out));
}

[[nodiscard]] bool nodes_equal_for_patch(const PropertyNode& a, const PropertyNode& b) noexcept {
    return a.id == b.id && a.parent_id == b.parent_id && a.children == b.children &&
           a.kind == b.kind && a.label == b.label && a.value == b.value && a.mixed == b.mixed &&
           a.is_component == b.is_component && a.is_container == b.is_container &&
           a.attr.flags == b.attr.flags && a.attr.min_value == b.attr.min_value &&
           a.attr.max_value == b.attr.max_value && a.enum_names == b.enum_names;
}

} // namespace

const PropertyNode* InspectorDom::find_by_path(std::string_view path) const noexcept {
    for (const PropertyNode& n : nodes) {
        if (n.path == path) {
            return &n;
        }
    }
    return nullptr;
}

core::JsonValue InspectorDom::to_json() const {
    core::JsonValue::Array sel_arr;
    for (const world::Entity e : selection) {
        core::JsonValue::Object eo;
        eo.emplace("index", core::JsonValue(e.index));
        eo.emplace("generation", core::JsonValue(e.generation));
        eo.emplace("world_id", core::JsonValue(static_cast<int64_t>(world_id)));
        sel_arr.emplace_back(std::move(eo));
    }
    core::JsonValue::Array node_arr;
    node_arr.reserve(nodes.size());
    for (const PropertyNode& n : nodes) {
        core::JsonValue::Object no;
        no.emplace("id", core::JsonValue(n.id));
        if (n.parent_id != kInvalidNodeId) {
            no.emplace("parent_id", core::JsonValue(n.parent_id));
        }
        no.emplace("path", core::JsonValue(n.path));
        no.emplace("component", core::JsonValue(n.component_name));
        no.emplace("field_path", core::JsonValue(n.field_path));
        no.emplace("label", core::JsonValue(n.label));
        no.emplace("kind", core::JsonValue(static_cast<uint32_t>(n.kind)));
        no.emplace("is_component", core::JsonValue(n.is_component));
        no.emplace("is_container", core::JsonValue(n.is_container));
        no.emplace("mixed", core::JsonValue(n.mixed));
        no.emplace("attr", attr_to_json(n.attr));
        no.emplace("value", n.mixed ? core::JsonValue(nullptr) : n.value);
        if (!n.enum_names.empty()) {
            core::JsonValue::Array enums;
            for (const std::string& en : n.enum_names) {
                enums.emplace_back(en);
            }
            no.emplace("enum_names", core::JsonValue(std::move(enums)));
        }
        node_arr.emplace_back(std::move(no));
    }
    core::JsonValue::Object root;
    root.emplace("revision", core::JsonValue(static_cast<int64_t>(revision)));
    root.emplace("world_id", core::JsonValue(static_cast<int64_t>(world_id)));
    root.emplace("selection", core::JsonValue(std::move(sel_arr)));
    root.emplace("nodes", core::JsonValue(std::move(node_arr)));
    return core::JsonValue(std::move(root));
}

InspectorDom build_inspector_dom(const world::World& world, const core::TypeRegistry& registry,
                                 std::span<const world::Entity> selection, uint64_t revision) {
    InspectorDom dom{};
    dom.world_id = world.id();
    dom.revision = revision;
    for (const world::Entity e : selection) {
        if (world.is_alive(e)) {
            dom.selection.push_back(e);
        }
    }
    if (dom.selection.empty()) {
        return dom;
    }

    std::vector<const core::TypeDescriptor*> shared_comps;
    for (const world::ComponentMeta& meta : world.registered_components()) {
        if (detail::is_hierarchy_internal_component(world, meta.id)) {
            continue;
        }
        const core::TypeDescriptor* td = registry.find(meta.type_id);
        if (!td) {
            td = registry.find_by_name(meta.name);
        }
        if (!td || !detail::is_component_layout_compatible(meta, *td)) {
            continue;
        }
        bool on_all = true;
        for (const world::Entity e : dom.selection) {
            if (!world.has_raw(e, meta.id)) {
                on_all = false;
                break;
            }
        }
        if (on_all) {
            shared_comps.push_back(td);
        }
    }
    std::sort(shared_comps.begin(), shared_comps.end(),
              [](const core::TypeDescriptor* a, const core::TypeDescriptor* b) {
                  return a->name < b->name;
              });

    for (const core::TypeDescriptor* td : shared_comps) {
        PropertyNode comp_node{};
        comp_node.component_name = std::string(td->name);
        comp_node.path = std::string(td->name);
        comp_node.label = std::string(td->name);
        comp_node.kind = core::FieldKind::Struct;
        comp_node.is_component = true;
        comp_node.is_container = true;
        const uint32_t comp_id = append_node(dom, std::move(comp_node));
        append_struct_fields(world, registry, dom.selection, *td, *td, comp_id, td->name, "", false,
                             dom);
    }
    return dom;
}

std::vector<PropertyPatch> diff_inspector_dom(const InspectorDom& previous,
                                              const InspectorDom& current) {
    std::vector<PropertyPatch> patches;
    std::unordered_map<std::string_view, const PropertyNode*> prev_map;
    prev_map.reserve(previous.nodes.size());
    for (const PropertyNode& n : previous.nodes) {
        prev_map.emplace(n.path, &n);
    }
    std::unordered_map<std::string_view, const PropertyNode*> cur_map;
    cur_map.reserve(current.nodes.size());
    for (const PropertyNode& n : current.nodes) {
        cur_map.emplace(n.path, &n);
    }

    for (auto it = previous.nodes.rbegin(); it != previous.nodes.rend(); ++it) {
        if (cur_map.find(it->path) == cur_map.end()) {
            PropertyPatch p{};
            p.kind = PatchKind::Remove;
            p.path = it->path;
            patches.push_back(std::move(p));
        }
    }
    for (const PropertyNode& cur : current.nodes) {
        const auto prev_it = prev_map.find(cur.path);
        if (prev_it == prev_map.end()) {
            PropertyPatch p{};
            p.kind = PatchKind::Insert;
            p.path = cur.path;
            if (cur.parent_id != kInvalidNodeId && cur.parent_id < current.nodes.size()) {
                p.parent_path = current.nodes[cur.parent_id].path;
            }
            p.node = cur;
            patches.push_back(std::move(p));
        } else if (!nodes_equal_for_patch(*prev_it->second, cur)) {
            PropertyPatch p{};
            p.kind = PatchKind::Update;
            p.path = cur.path;
            if (cur.parent_id != kInvalidNodeId && cur.parent_id < current.nodes.size()) {
                p.parent_path = current.nodes[cur.parent_id].path;
            }
            p.node = cur;
            patches.push_back(std::move(p));
        }
    }
    return patches;
}

} // namespace astral::editor_core
