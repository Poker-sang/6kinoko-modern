#include "kinoko/script_diagnostics.hpp"
#include "kinoko/game_script_api.h"
#include "kinoko/game_script_host.h"
#include "kinoko/game_host.h"
#include "kinoko/scene_operations.h"
#include "kinoko/actor_records.hpp"
#include "kinoko/map_activation.h"
#include "kinoko/map_render.h"
#include "kinoko/pat_animation.h"
#include "kinoko/stage_runtime.h"
#include "kinoko/render_queue.h"
#include "kinoko/squirrel_host_object.hpp"
#include "kinoko/squirrel_host_compat.h"

#include <atomic>
#include <cstdio>

extern "C" void kinoko_trace_i32(const char*, int32_t);

namespace {
using namespace kinoko::script;

// Each by-value argument already owns one reference. Declare the environment
// guard first so the closure is released before its environment.
class ConsumedObject final {
public:
    explicit ConsumedObject(KinokoOwnedObjectWords& object) : object_(object) {}
    ~ConsumedObject() { kinoko_sqplus_object_destroy(&object_); }
    ConsumedObject(const ConsumedObject&) = delete;
    ConsumedObject& operator=(const ConsumedObject&) = delete;

private:
    KinokoOwnedObjectWords& object_;
};
}
extern "C" int32_t kinoko_script_load_animation(const char* path) {
    char directory[260]{};
    static std::atomic<int32_t> trace_count;
    const auto trace=++trace_count;
    if(trace<=32) { kinoko_trace_i32("actor:load-animation-entry",diagnostic_address(path)); diagnostic_name("actor:load-animation-path",path); }
    kinoko_game_split_path(path,directory);
    kinoko_trace_i32("464f80:path",diagnostic_address(path));
    diagnostic_name("464f80:path-text",path);
    kinoko_trace_i32("464f80:directory",diagnostic_address(directory));
    const auto result=kinoko_pat_load(kinoko_game_objects()->actors,path,directory);
    if(trace<=32) kinoko_trace_i32("actor:load-animation-result",result);
    return result; // 4696ED returns the PAT result; old reconstruction returned zero.
}
extern "C" void* kinoko_script_clear_actors() { return kinoko_actor_manager_reset(kinoko_game_objects()->actors); }
extern "C" int32_t kinoko_script_move_actors(float dx,float dy) {
    const auto& objects=*kinoko_game_objects();
    kinoko_actor_move_with_camera(objects.actors,objects.camera,dx,dy); return 0;
}
extern "C" void* kinoko_script_refresh_collision() { return kinoko_collision_refresh(kinoko_game_collision_state()); }
extern "C" int32_t kinoko_script_clear_collision() { return kinoko_collision_reset(kinoko_game_collision_state(),kinoko_game_objects()->actors); }
extern "C" KinokoActor* kinoko_script_create_collision(const char* name) {
    return kinoko_collision_register_map(kinoko_game_collision_state(),kinoko_map_lookup_layout(kinoko_game_objects()->map,name));
}
extern "C" int32_t kinoko_script_load_act(const char* path) { return kinoko_stage_load(path)!=nullptr; }
extern "C" int32_t kinoko_script_load_map(const char* path) {
    static int32_t trace_count;
    if(trace_count<32) { kinoko_trace("469840:LoadMap-entry"); diagnostic_name("469840:path",path); }
    const auto result=kinoko_game_load_map_file(path);
    if(trace_count<32) { kinoko_trace_i32("469840:LoadMap-result",result); ++trace_count; }
    return static_cast<uint8_t>(result)!=0; // 469856 tests AL, not the complete word.
}
extern "C" int32_t kinoko_script_release_map() { return kinoko_game_release_map_state(); }
extern "C" int32_t kinoko_script_clear_render_layers() {
    return static_cast<int32_t>(reinterpret_cast<uintptr_t>(kinoko_clear_render_queue()));
}
extern "C" void* kinoko_script_create_render_layer(const char* name) { return kinoko_scene_create_render_layer(name); }

extern "C" int32_t kinoko_script_set_global_update(KinokoOwnedObjectWords closure, KinokoOwnedObjectWords environment) {
    ConsumedObject environment_owner(environment), closure_owner(closure);
    auto& state = *kinoko_game_global_callback();
    static std::atomic<int32_t> trace_count;
    if (++trace_count <= 8) {
        kinoko_trace("stagevm:set-global-update");
        kinoko_trace_i32("stagevm:set-global-first-type", closure.type);
        kinoko_trace_i32("stagevm:set-global-first-data", static_cast<int32_t>(closure.value));
        kinoko_trace_i32("stagevm:set-global-second-type", environment.type);
        kinoko_trace_i32("stagevm:set-global-second-data", static_cast<int32_t>(environment.value));
    }
    {
        // Retain both values before replacing either half of a live callback.
        KinokoScriptCallback replacement{};
        ConsumedObject temporary_environment(replacement.environment), temporary_closure(replacement.closure);
        if (closure.type == OT_CLOSURE) {
            replacement.vm = kinoko_actor_default_vm();
            kinoko_sqplus_object_copy_construct(&replacement.environment, &environment);
            kinoko_sqplus_object_copy_construct(&replacement.closure, &closure);
        } else {
            kinoko_game_initialize_callback(&replacement);
        }
        state.vm = replacement.vm;
        kinoko_sqplus_object_assign(&state.environment, &replacement.environment);
        kinoko_sqplus_object_assign(&state.closure, &replacement.closure);
    }
    if (trace_count <= 8) {
        kinoko_trace_i32("stagevm:set-global-vm", diagnostic_address(state.vm));
        kinoko_trace_i32("stagevm:set-global-env-type", state.environment.type);
        kinoko_trace_i32("stagevm:set-global-env-data", static_cast<int32_t>(state.environment.value));
        kinoko_trace_i32("stagevm:set-global-func-type", state.closure.type);
        kinoko_trace_i32("stagevm:set-global-func-data", static_cast<int32_t>(state.closure.value));
    }
    return 0;
}
extern "C" int32_t kinoko_script_set_init(int32_t id, KinokoOwnedObjectWords closure, KinokoOwnedObjectWords environment) {
    ConsumedObject environment_owner(environment), closure_owner(closure);
    if (closure.type != OT_CLOSURE || environment.type != OT_TABLE) return 0;
    char name[256];
    std::snprintf(name, sizeof(name), "Init%04x", static_cast<unsigned>(id));
    const auto result = kinoko_sqplus_object_raw_set_name(&environment, name, &closure);
    kinoko_trace_i32("actor:init-registration-id", id);
    kinoko_trace_i32("actor:init-registration-result", result);
    return result;
}
extern "C" KinokoOwnedObjectWords* kinoko_script_create_actor(KinokoOwnedObjectWords* result,
    KinokoOwnedObjectWords closure, float x, float y, float z, KinokoOwnedObjectWords argument) {
    ConsumedObject argument_owner(argument), closure_owner(closure);
    if (!result) return nullptr;
    auto* manager = kinoko_game_objects()->actors;
    static std::atomic<int32_t> trace_count;
    const auto trace = ++trace_count;
    if (trace <= 32) {
        kinoko_trace_i32("actor-create:result-object", diagnostic_address(result));
        kinoko_trace_i32("actor-create:manager-state", diagnostic_address(manager));
        kinoko_trace_i32("actor-create:first-type", closure.type);
        kinoko_trace_i32("actor-create:first-data", static_cast<int32_t>(closure.value));
        kinoko_trace_i32("actor-create:second-type", argument.type);
        kinoko_trace_i32("actor-create:second-data", static_cast<int32_t>(argument.value));
    }
    if (!closure.vtable) closure.vtable = kinoko_squirrel_object_vtable();
    if (!argument.vtable) argument.vtable = kinoko_squirrel_object_vtable();
    // Native manager borrows these values throughout initialization. The owning
    // by-value parameters remain alive until after result's reference is acquired.
    auto* actor = kinoko_actor_manager_create(manager, &closure, x, y, z, &argument, nullptr);
    if (trace <= 32) kinoko_trace_i32("actor-create:callback-result", diagnostic_address(actor));
    kinoko_sqplus_object_initialize(result);
    if (actor) {
        const kinoko::actor::ActorView view(actor);
        kinoko_sqplus_object_assign(result, view.bytes(&kinoko::actor::ActorRecord::script_object));
    }
    return result;
}
extern "C" int32_t kinoko_script_create_map_actors(const char* name, KinokoOwnedObjectWords environment) {
    ConsumedObject owner(environment);
    const auto& objects = *kinoko_game_objects();
    auto* layout = kinoko_map_lookup_layout(objects.map, name);
    diagnostic_name("actor:map-layer", name);
    kinoko_trace_i32("actor:map-layout", diagnostic_address(layout));
    if (!layout) return 0;
    return kinoko_map_create_actors(objects.actors, layout, reinterpret_cast<const KinokoSquirrelObject*>(&environment));
}
extern "C" int32_t kinoko_script_create_event(const char* name, KinokoOwnedObjectWords closure, KinokoOwnedObjectWords environment) {
    ConsumedObject environment_owner(environment), closure_owner(closure);
    return kinoko_map_create_events(kinoko_game_objects()->map, kinoko_actor_default_vm(), name,
        reinterpret_cast<const KinokoSquirrelObject*>(&closure), reinterpret_cast<const KinokoSquirrelObject*>(&environment));
}
