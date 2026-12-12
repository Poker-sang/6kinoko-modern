#include "kinoko/act_runtime.h"
#include "kinoko/map_activation.h"
#include "kinoko/map_containers.h"
#include "kinoko/map_layout_records.hpp"
#include "kinoko/map_manager_records.hpp"
#include "kinoko/map_render.h"
#include "kinoko/squirrel_host_compat.h"
#include "allocation_failure.hpp"
#include "squirrel_bridge_test_support.hpp"
#include <cstdlib>

namespace {
using namespace bridge_test;
using namespace kinoko::map;
LayoutRecord layout{};
Placement initial[2]{{1}, {2}};
Placement replacement[3]{{3}, {4}, {5}};
kinoko_mcd_chip chip{};
int events, actors;
bool missing;

SQInteger change_buffer(HSQUIRRELVM vm) {
    const auto id = get_integer(vm, 2);
    require(id == (events ? 4 : 1), "event reads the current placement buffer");
    ++events;
    layout.placements = {replacement, replacement + 3, nullptr};
    return 0;
}

const KinokoSquirrelObject* borrow(const kinoko::script::ObjectStorage& object) {
    return reinterpret_cast<const KinokoSquirrelObject*>(&object);
}
}

extern "C" {
SQVM* kinoko_primary_vm;
KinokoRenderLayerMethods kinoko_map_render_layer_methods_storage{};
const void* kinoko_squirrel_object_vtable() { static int identity; return &identity; }
void kinoko_host_free_allocation(int32_t* allocation) { std::free(allocation); }
void kinoko_trace(const char*) {}
void kinoko_trace_i32(const char*, int32_t) {}
void kinoko_trace_squirrel_name(const char*, int32_t) {}
KinokoActLayout* kinoko_map_lookup_layout(KinokoMapManager*, const char*) {
    return missing ? nullptr : reinterpret_cast<KinokoActLayout*>(&layout);
}
kinoko_mcd_data* kinoko_map_layer_chip_data(KinokoActLayout*) { return nullptr; }
kinoko_mcd_chip* kinoko_mcd_find_chip(kinoko_mcd_data*, uint32_t) { return &chip; }
KinokoActor* kinoko_actor_create_map_instance(KinokoActorManager*, const KinokoSquirrelObject* callback,
    float, float, int32_t id, const unsigned char*) {
    require(kinoko::script::ObjectView(callback).value()._type == OT_CLOSURE && id == 1, "borrowed initializer");
    ++actors;
    layout.placements = {};
    static int token;
    return reinterpret_cast<KinokoActor*>(&token);
}
}

int main() try {
    Machine machine;
    auto* vm = kinoko_primary_vm = machine.get();
    ManagerRecord storage{};
    auto* manager = reinterpret_cast<KinokoMapManager*>(&storage);
    kinoko_map_containers_construct(manager);
    LayerRecord owner{};
    layout.owning_layer = reinterpret_cast<KinokoActLayer*>(&owner);
    layout.placements = {initial, initial + 2, nullptr};

    Pair root(vm), handler(vm);
    sq_pushroottable(vm);
    sq_pushstring(vm, "change_buffer", -1);
    sq_newclosure(vm, change_buffer, 0);
    require(SQ_SUCCEEDED(sq_newslot(vm, -3, SQFalse)), "register callback");
    evaluate(vm, "return function(id, l, t, r, b) { ::change_buffer(id); };", &handler);
    sq_pushstring(vm, "Init0001", -1);
    handler.push();
    require(SQ_SUCCEEDED(sq_newslot(vm, -3, SQFalse)), "register initializer");
    root.capture();
    const kinoko::script::ObjectStorage environment{kinoko_squirrel_object_vtable(), root.get()};
    const kinoko::script::ObjectStorage callback{kinoko_squirrel_object_vtable(), handler.get()};
    const auto create = [&] {
        return kinoko_map_create_events(manager, vm, "fixture", borrow(callback), borrow(environment));
    };
    const auto base = sq_gettop(vm);
    kinoko::test::allocations_before_failure = 0;
    require(create() == -1 && events == 0 && !kinoko_map_event_count(manager), "no callback on allocation failure");
    missing = true;
    require(create() == 0 && kinoko_map_event_count(manager) == 1 && !kinoko_map_event_at(manager, 0),
        "a missing layout still reserves an event slot");
    missing = false;
    require(create() == 2 && events == 2, "replacement cannot extend the current pass");

    layout.placements = {initial, initial + 2, nullptr};
    auto* current = kinoko_map_lookup_layout(manager, "fixture");
    require(kinoko_map_create_actors(nullptr, current, borrow(environment)) == 1 && actors == 1,
        "clearing the placements ends the pass");
    layout.placements = {nullptr, initial + 1, nullptr};
    require(create() == 0 && events == 2, "invalid buffer cannot invoke callbacks");
    top(vm, base, "callbacks restore the VM stack");
    kinoko_map_containers_destroy(manager);
    kinoko_primary_vm = nullptr;
} catch (const std::exception& error) {
    std::fprintf(stderr, "map activation: %s\n", error.what());
    return 1;
}
