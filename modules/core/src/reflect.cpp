#include "astral/core/reflect.hpp"

#include <algorithm>

namespace astral::core {

const TypeDescriptor& TypeRegistry::register_type(TypeDescriptor desc) {
    const TypeId id = desc.id;
    const std::string_view name = desc.name;
    auto [it, inserted] = by_id_.insert_or_assign(id, std::move(desc));
    (void)inserted;
    by_name_[name] = id;
    return it->second;
}

const TypeDescriptor* TypeRegistry::find(TypeId id) const noexcept {
    const auto it = by_id_.find(id);
    return it != by_id_.end() ? &it->second : nullptr;
}

const TypeDescriptor* TypeRegistry::find_by_name(std::string_view name) const noexcept {
    const auto it = by_name_.find(name);
    if (it == by_name_.end()) {
        return nullptr;
    }
    return find(it->second);
}

std::vector<const TypeDescriptor*> TypeRegistry::all_types() const {
    std::vector<const TypeDescriptor*> out;
    out.reserve(by_id_.size());
    for (const auto& [id, desc] : by_id_) {
        (void)id;
        out.push_back(&desc);
    }
    std::sort(out.begin(), out.end(),
              [](const TypeDescriptor* a, const TypeDescriptor* b) { return a->name < b->name; });
    return out;
}

} // namespace astral::core
