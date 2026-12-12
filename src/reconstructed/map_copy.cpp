#include "map_container_storage.hpp"
#include "kinoko/act_resource.h"
#include "kinoko/squirrel_host_compat.h"
#include <cstdlib>
#include <new>
#include <optional>

using namespace kinoko::map;
extern "C" KinokoMapManager* kinoko_map_manager_assign(KinokoMapManager *destination, KinokoMapManager *source) {
    if (!destination || !source) return nullptr;
    if (destination == source) {
        kinoko_sqplus_object_assign(destination, source);
        return destination;
    }

    const auto* original = containers(source);
    if (!containers(destination) || !original) return nullptr;
    // Even an empty list can allocate a sentinel. Finish all allocations
    // before transferring the player or publishing any part of the copy.
    std::optional<Containers> pending;
    try {
        pending.emplace();
        for (const auto& layer : original->layers)
            pending->layers.push_back(render_layer(layer.layout));
        pending->events = original->events;
    } catch (const std::bad_alloc&) {
        return nullptr;
    }

    const ManagerView out(destination), in(source);
    kinoko_sqplus_object_assign(destination, source);
    out.set(&ManagerRecord::source_act, in.get(&ManagerRecord::source_act));
    out.set(&ManagerRecord::source_holder, in.get(&ManagerRecord::source_holder));
    // The old player's destructor must still see the destination's old nodes.
    auto *player = in.get(&ManagerRecord::player);
    in.set(&ManagerRecord::player, static_cast<KinokoActRuntime *>(nullptr));
    auto *previous = out.get(&ManagerRecord::player);
    if (player != previous && previous) {
        kinoko_act_runtime_dispose(previous);
        std::free(previous);
    }
    out.set(&ManagerRecord::player, player);
    // Disposal can replace the manager's container owner.
    auto* target = containers(destination);
    if (!target) return nullptr;
    target->layers.swap(pending->layers);
    if (pending->events.size() > target->events.capacity())
        target->events.swap(pending->events);
    else
        target->events.assign(pending->events.begin(), pending->events.end());
    out.set(&ManagerRecord::unknown52, in.get(&ManagerRecord::unknown52));
    out.set(&ManagerRecord::last_id, in.get(&ManagerRecord::last_id));
    out.set(&ManagerRecord::last_bounds, in.get(&ManagerRecord::last_bounds));
    out.set(&ManagerRecord::width, in.get(&ManagerRecord::width));
    out.set(&ManagerRecord::height, in.get(&ManagerRecord::height));
    return destination;
}
