#include "kinoko/game_host.h"
#include "kinoko/application.h"
#include "kinoko/file_io.h"
#include "kinoko/render_target.h"
#include "kinoko/timer_events.h"
#include "kinoko/map_manager.h"
#include "kinoko/scene_operations.h"
#include "kinoko/graphics_device.h"
#include "kinoko/renderer.h"
#include "kinoko/stage_cleanup.h"
#include "kinoko/script_diagnostics.hpp"
#include <new>

extern "C" void kinoko_trace_i32(const char*, int32_t);

namespace {
bool initialize_services() try {
    kinoko_graphics_initialize_runtime();
    kinoko_renderer_construct();
    kinoko_initialize_texture_cache();
    kinoko_archive_initialize();
    if (kinoko_register_stage_list_cleanup() || kinoko_register_render_queue_cleanup() ||
        kinoko_register_sound_tree_cleanup()) return false;
    kinoko_application_construct();
    kinoko_frame_timer_initialize();
    return true;
} catch (const std::bad_alloc&) {
    return false;
}
}

extern "C" int32_t kinoko_runtime_initialize_objects(const KinokoRuntimeBootSymbols* symbols) {
    if (!symbols || !symbols->map || !symbols->actors || !symbols->render_layer_owner_slot) return 0;
    // Process cleanup and the timer are registered once. Retrying a failed
    // manager constructor must not reset a service or duplicate its callbacks.
    static const bool services_ready = initialize_services();
    if (!services_ready) return 0;
    static bool initialized = false;
    static bool map_constructed = false;
    if (initialized) return 1;
    if (!map_constructed) {
        if (!kinoko_map_manager_construct(symbols->map)) {
            kinoko_trace("map-manager:init-failed");
            return 0;
        }
        map_constructed = true;
        kinoko_trace_i32("map-manager:sentinel",
            kinoko::script::diagnostic_address(kinoko_map_manager_containers(symbols->map)));
    }
    if (!kinoko_actor_manager_construct(symbols->actors)) {
        kinoko_trace("actor-manager:construct-failed");
        return 0;
    }
    *symbols->render_layer_owner_slot = symbols->actors;
    kinoko_actor_trace_render_layers(symbols->actors);
    initialized = true;
    return 1;
}
