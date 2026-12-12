#include "act_binding_detail.hpp"
#include "kinoko/act_mesh.hpp"
#include "kinoko/act_runtime.h"
#include "kinoko/map_layout_records.hpp"
#include "kinoko/memory_access.hpp"
#include "kinoko/squirrel_game_objects.h"

using kinoko::act::binding::LocalScriptObject;
using kinoko::act::binding::native_instance_argument;

intptr_t kinoko_map_get_chip_layout(SQVM* vm) {
    int32_t index = -1;
    auto* layout = native_instance_argument<KinokoActLayout>(vm, &index);
    if (!layout) return 0;
    if (index < 0 || index >= kinoko::map::placement_count(layout)) {
        sq_pushnull(vm);
        return 1;
    }
    kinoko::act::ScriptRoot root(vm);
    if (!root) return 0;
    LocalScriptObject klass(vm), instance(vm);
    // A scripted _get can replace or shorten the placement buffer.
    auto* placement = kinoko_sqrat_get(root.get(), "ChipLayout", klass.data())
        ? kinoko::map::placement_at(layout, index) : nullptr;
    if (placement && kinoko_create_unbound_instance(vm, klass.data(), placement, instance.data()))
        sq_pushobject(vm, kinoko::script::pair::read(instance.data()));
    else
        sq_pushnull(vm);
    return 1;
}

intptr_t kinoko_resource_get_chip_info(SQVM* vm) {
    int32_t id = 0;
    auto* resource = native_instance_argument<KinokoActResource>(vm, &id);
    if (!resource) return 0;
    const auto key = static_cast<uint32_t>(id);
    const auto& data = kinoko::act::chip_resource(resource).data;
    const auto* found = data && data->chips ? kinoko_mcd_find_chip(data.get(), key) : nullptr;
    if (!found) {
        sq_pushnull(vm);
        return 1;
    }
    const auto index = static_cast<uint32_t>(found - data->chips);
    kinoko::act::ScriptRoot root(vm);
    LocalScriptObject instance(vm), klass(vm);
    // _get may reload the shared data. Reuse only the index if the ID still matches.
    if (root && kinoko_sqrat_get(root.get(), "ChipInfo", klass.data()) && data && data->chips) {
        auto* chip = index < data->chip_count && data->chips[index].chip_id == key
            ? &data->chips[index] : kinoko_mcd_find_chip(data.get(), key);
        if (chip && kinoko_create_unbound_instance(vm, klass.data(), chip->bytes, instance.data())) {
            sq_pushobject(vm, kinoko::script::pair::read(instance.data()));
            return 1;
        }
    }
    sq_pushnull(vm);
    return 1;
}

int32_t kinoko_get_act_resource_class(SQVM* vm, KinokoActResource* resource, int32_t* out) {
    if (!vm || !resource || !out) return 0;
    const auto* methods = kinoko::memory::load<const void*>(resource);
    const bool mesh = methods == kinoko::mesh::resource_methods();
    if (!mesh && methods != kinoko_act_host_symbols()->chip_resource_vtable) {
        const auto klass = kinoko::script::pair::read(kinoko_resource2d_class_pair);
        if (klass._type != OT_CLASS || !kinoko::script::data_bits(klass)) return 0;
        kinoko::script::pair::write(out, klass);
        kinoko_sqrat_retain_pair(vm, out);
        return 1;
    }
    kinoko::act::ScriptRoot root(vm);
    if (!root) return 0;
    return mesh ? kinoko_publish_mesh_resource_class(vm, root.get(), out)
                : kinoko_publish_chip_resource_class(vm, root.get(), out);
}
