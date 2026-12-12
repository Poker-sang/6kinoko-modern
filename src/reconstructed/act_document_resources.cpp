#include "kinoko/act_document.h"
#include "kinoko/act_document_records.hpp"
#include "kinoko/act_method_dispatch.hpp"
#include "kinoko/act_texture_resource.hpp"
#include <cstring>

using namespace kinoko::act;

namespace {
// A virtual call can replace or shrink the backing array. Only the logical
// index survives a call. A failed resource must not skip the remaining ones.
template<class Visit>
uint8_t visit_resources(DocumentView view, Visit visit) {
    uint8_t result = 1;
    for (int32_t index = 0;; ++index) {
        const auto resources = view.get(&DocumentRecord::resources);
        int32_t count;
        if (!resources.checked_count(count)) return 0;
        if (index >= count) return result;
        auto* resource = resources.slot(index);
        result &= resource ? visit(resource, index) : 0;
    }
}
}

extern "C" int32_t kinoko_act_document_load_resources(KinokoActDocument *document, const char *prefix) {
    return document ? DocumentMethods(document).load_resources(prefix) : 0;
}

// 4289C0: preserve type query order, virtual receivers, non-short-circuit
// accumulation and re-reading the resource end after each resource callback.
extern "C" int32_t __fastcall kinoko_method_load_act_resources(
    KinokoActDocument *document, void *, const char *prefix) {
    if (!document) return 0;
    const DocumentView view(document);
    const kinoko::legacy::StringView path(view.bytes(&DocumentRecord::resource_path));
    if (prefix) {
        const auto length = std::strlen(prefix);
        if (length > UINT32_MAX || !path.assign(prefix, static_cast<uint32_t>(length))) return 0;
    }
    return visit_resources(view, [path](ResourceRecord* resource, int32_t) -> uint8_t {
        const ResourceMethods methods(resource);
        if (auto* texture = methods.query(ResourceKind::texture))
            return ResourceMethods(texture).load(path.data());
        if (auto* target = methods.query(ResourceKind::render_target)) {
            const auto& image = texture_resource(target);
            return ResourceMethods(target).create_target(image.width, image.height);
        }
        if (auto* mesh = methods.query(ResourceKind::mesh))
            return ResourceMethods(mesh).load(path.data());
        if (auto* chip = methods.query(ResourceKind::chip))
            return ResourceMethods(chip).load(path.data());
        return 0;
    });
}

namespace {
// 428AF0/428BD0: only a real CActResource2D unloads/reloads here. Targets,
// Mesh and Chip are recognized but skipped, not coerced to a texture resource.
uint8_t transition_resources(KinokoActDocument *document, bool suspend) {
    if (!document) return 0;
    const DocumentView view(document);
    if (view.get(&DocumentRecord::resources_suspended) == static_cast<uint8_t>(suspend)) return 0;
    view.set(&DocumentRecord::resources_suspended, static_cast<uint8_t>(suspend));
    const kinoko::legacy::StringView path(view.bytes(&DocumentRecord::resource_path));
    return visit_resources(view, [&](ResourceRecord* resource, int32_t index) -> uint8_t {
        if (auto* texture = ResourceMethods(resource).query(ResourceKind::texture))
            return suspend ? ResourceMethods(texture).unload() : ResourceMethods(texture).load(path.data());
        // Transition queries also re-read the slot between type checks.
        const auto query = [&](ResourceKind kind) {
            const auto resources = view.get(&DocumentRecord::resources);
            int32_t count;
            if (!resources.checked_count(count) || index >= count) return false;
            auto* current = resources.slot(index);
            return current && ResourceMethods(current).query(kind);
        };
        return query(ResourceKind::render_target) || query(ResourceKind::mesh) || query(ResourceKind::chip);
    });
}
}
extern "C" int32_t __fastcall kinoko_method_suspend_act_resources(KinokoActDocument *document,void *) {
    return transition_resources(document,true);
}
extern "C" int32_t __fastcall kinoko_method_resume_act_resources(KinokoActDocument *document,void *) {
    return transition_resources(document,false);
}
