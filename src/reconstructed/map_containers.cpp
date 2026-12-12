#include "map_container_storage.hpp"
#include "kinoko/memory_access.hpp"
#include <new>
#include <iterator>

using namespace kinoko::map;
extern "C" void kinoko_map_containers_construct(KinokoMapManager* manager) {
    if (manager) ManagerView(manager).set(&ManagerRecord::containers, kinoko::memory::allocate_container<Containers>());
}
extern "C" void kinoko_map_containers_clear(KinokoMapManager* manager) {
    if (auto* state = containers(manager)) {
        state->events.clear(); // 46F620 retains vector capacity
        state->layers.clear(); // borrowed layouts are never destroyed here
    }
}
extern "C" void kinoko_map_containers_destroy(KinokoMapManager* manager) {
    if (!manager) return;
    delete containers(manager);
    ManagerView(manager).set(&ManagerRecord::containers, static_cast<Containers*>(nullptr));
}
extern "C" KinokoRenderLayer* kinoko_map_append_render(KinokoMapManager* manager, KinokoActLayout* layout) {
    auto* state = containers(manager);
    if (!state || state->layers.size() == state->layers.max_size() || state->layers.size() >= UINT32_MAX)
        return nullptr;
    try {
        auto& layer = state->layers.emplace_back(render_layer(layout));
        return reinterpret_cast<KinokoRenderLayer*>(&layer);
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}
extern "C" uint32_t kinoko_map_render_count(KinokoMapManager* manager) {
    const auto* state = containers(manager);
    return state ? static_cast<uint32_t>(state->layers.size()) : 0;
}
extern "C" KinokoRenderLayer* kinoko_map_render_at(KinokoMapManager* manager, uint32_t index) {
    auto* state = containers(manager);
    if (!state || index >= state->layers.size()) return nullptr;
    return reinterpret_cast<KinokoRenderLayer*>(&*std::next(state->layers.begin(), index));
}
extern "C" int32_t kinoko_map_append_event(KinokoMapManager* manager, KinokoActLayout* layout) {
    auto* state = containers(manager);
    if (!state || state->events.size() == state->events.max_size() || state->events.size() >= UINT32_MAX)
        return 0;
    try {
        state->events.push_back(layout);
        return 1;
    } catch (const std::bad_alloc&) {
        return 0;
    }
}
extern "C" uint32_t kinoko_map_event_count(KinokoMapManager* manager) {
    const auto* state = containers(manager);
    return state ? static_cast<uint32_t>(state->events.size()) : 0;
}
extern "C" KinokoActLayout* kinoko_map_event_at(KinokoMapManager* manager, uint32_t index) {
    const auto* state = containers(manager);
    return state && index < state->events.size() ? state->events[index] : nullptr;
}
extern "C" uint32_t kinoko_map_event_capacity(KinokoMapManager* manager) {
    const auto* state = containers(manager);
    return state ? static_cast<uint32_t>(state->events.capacity()) : 0;
}
