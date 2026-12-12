#pragma once
#include "kinoko/map_containers.h"
#include "kinoko/map_layout_records.hpp"
#include "kinoko/map_manager_records.hpp"
#include <list>
#include <vector>

extern "C" KinokoRenderLayerMethods kinoko_map_render_layer_methods_storage;

namespace kinoko::map {
struct Containers {
    std::list<RenderLayerRecord> layers;
    std::vector<KinokoActLayout*> events;
};

inline Containers* containers(KinokoMapManager* manager) {
    return manager ? ManagerView(manager).get(&ManagerRecord::containers) : nullptr;
}

inline RenderLayerRecord render_layer(KinokoActLayout* layout) {
    return {&kinoko_map_render_layer_methods_storage, layout};
}
static_assert(sizeof(RenderLayerRecord) == 2 * sizeof(void*));
}
