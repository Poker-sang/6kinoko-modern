#include "kinoko/runtime_util.hpp"
#include "kinoko/runtime_clock.h"
#include "kinoko/string_runtime.hpp"
#include "kinoko/act_method_dispatch.hpp"
#include "kinoko/act_texture_resource.hpp"
#include "sqpcheader.h"
#include "sqtable.h"
#include "sqclass.h"
#include "kinoko/act_resource_records_io.hpp"
#include "kinoko/act_key_records.hpp"
#include "kinoko/act_layer_lifecycle.h"
#include "kinoko/act_ownership.hpp"
#include "kinoko/act_document.h"
#include "kinoko/act_layer_access.h"
#include "kinoko/act_resource_records.hpp"
#include "kinoko/stage_records.hpp"
#include "kinoko/runtime_sync.hpp"
#include "kinoko/map_chip_cache.hpp"
#include "kinoko/act_mesh.hpp"
#include "kinoko/act_array.hpp"
#include "kinoko/act_layer_storage.hpp"
#include "kinoko/act_script_class.hpp"
#include "kinoko/string_layout.h"
#include "kinoko/squirrel_pair.hpp"
#include "kinoko/script_diagnostics.hpp"
// Recovered ACT behavior with typed C++ storage and explicit script boundaries.
#include "kinoko/act_runtime.h"
#include "kinoko/act_host.h"
#include "kinoko/diagnostics.h"
#include "kinoko/memory_access.hpp"
#include "kinoko/legacy_string.hpp"
#include "kinoko/sqrat_object_bridge.h"
#include "kinoko/native_property_bridge.h"
#include "kinoko/squirrel_binding.h"
#include "kinoko/squirrel_native_calls.h"
#include "kinoko/squirrel_game_objects.h"
#include "kinoko/squirrel_native_arguments.h"
#include "kinoko/squirrel_host_compat.h"
#include "kinoko/squirrel_legacy_api.h"
#include "kinoko/squirrel_source_runtime.h"
#include "kinoko/squirrel_compile_bridge.h"
#include "kinoko/squirrel_value_bridge.h"
#include "kinoko/actor_methods.h"
#include "kinoko/actor_animation.h"
#include "kinoko/actor_cleanup.h"
#include "kinoko/act_clone.h"
#include "kinoko/act_resource.h"
#include "kinoko/actor_lifecycle.h"
#include "kinoko/legacy_method_entries.h"
#include "kinoko/script_callbacks.h"
#include "kinoko/squirrel_object.h"
#include "kinoko/texture_store.h"
#include "kinoko/map_render.h"
#include "kinoko/map_layout_records.hpp"
#include "kinoko/sprite.h"
#include "kinoko/game_math.h"
#include "kinoko/method_entry.hpp"
#include "kinoko/upstream_bindings.hpp"
#include "kinoko/squirrel_host_object.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace {
const int32_t* pair_bytes(const int32_t* p) { return p; }
int32_t* pair_bytes(int32_t* p) { return p; }
template<size_t N> const int32_t* pair_bytes(const std::array<int32_t,N>& p) { return p.data(); }
template<size_t N> int32_t* pair_bytes(std::array<int32_t,N>& p) { return p.data(); }
template<class T> intptr_t pair_data(const T& p) { return kinoko::script::data_bits(kinoko::script::pair::read(pair_bytes(p))); }
template<class D,class S> void copy_pair(D& out,const S& in) { kinoko::script::pair::write(pair_bytes(out),kinoko::script::pair::read(pair_bytes(in))); }
kinoko::act::ScriptValueStorage pair_storage(const int32_t* p) { kinoko::act::ScriptValueStorage out{}; copy_pair(out,p); return out; }
SQRESULT get_game_integer(SQVM* vm,SQInteger index,int32_t* out) {
    SQInteger value{}; const auto result=sq_getinteger(vm,index,&value);
    if(SQ_SUCCEEDED(result)) *out=static_cast<int32_t>(value);
    return result;
}
}

namespace {
// Byte-backed views of the fields consumed by ACT publication. The source
// records remain owned by the ACT loader; these views never copy or destroy
// their embedded strings or pointer vectors. Offsets match 450950/450F30.
struct ResourcePublicationRecord {
    const void* vtable;
    int32_t id;
    kinoko::legacy::StringRecord name;
};
static_assert(offsetof(ResourcePublicationRecord,name)==offsetof(kinoko::act::TextureResource,name));
using ResourcePublicationView = kinoko::native::RecordView<ResourcePublicationRecord>;

struct PropertyAccess {
    intptr_t (*get)(SQVM*);
    intptr_t (*set)(SQVM*);
};
struct OffsetProperty {
    const char* name;
    int32_t offset;
    PropertyAccess access;
};

// The original class property tables live in pairs of global SQObject slots.
// Assignment adds a reference and releases the previous value. The VM owns
// temporary handles; these slots retain the class-level setter/getter tables.
struct PublishedPropertyTables {
    int32_t* setters;
    int32_t* getters;
    bool valid() const {
        return setters[0] == OT_TABLE && pair_data(setters) != 0 &&
               getters[0] == OT_TABLE && pair_data(getters) != 0;
    }
    bool ensure(SQVM* vm) const {
        if (valid()) return true;
        int32_t first[sizeof(HSQOBJECT)/sizeof(int32_t)] = {static_cast<int32_t>(OT_NULL), 0};
        int32_t second[sizeof(HSQOBJECT)/sizeof(int32_t)] = {static_cast<int32_t>(OT_NULL), 0};
        const bool created = kinoko_sqrat_new_table(vm, first) &&
                             kinoko_sqrat_new_table(vm, second);
        if (created) {
            kinoko_sqrat_assign_pair(vm, setters, first);
            kinoko_sqrat_assign_pair(vm, getters, second);
        }
        kinoko_sqrat_release_pair(vm, first);
        kinoko_sqrat_release_pair(vm, second);
        return created;
    }
    void clear(SQVM* vm) const {
        const int32_t empty[sizeof(HSQOBJECT)/sizeof(int32_t)] = {static_cast<int32_t>(OT_NULL), 0};
        kinoko_sqrat_assign_pair(vm, setters, empty);
        kinoko_sqrat_assign_pair(vm, getters, empty);
    }
    bool add(SQVM* vm, const char* name, int32_t offset, void* getter, void* setter) const {
        return kinoko_sqrat_set_offset_closure(vm, getters, name, offset, getter) &&
               kinoko_sqrat_set_offset_closure(vm, setters, name, offset, setter);
    }
    bool add(SQVM* vm, const OffsetProperty& property) const {
        const auto& [name, offset, access] = property;
        if (!access.set)
            return kinoko_sqrat_set_offset_closure(vm, getters, name, offset, reinterpret_cast<void*>(access.get));
        return add(vm, name, offset, reinterpret_cast<void*>(access.get), reinterpret_cast<void*>(access.set));
    }
    template<size_t N>
    bool add_all(SQVM* vm, const OffsetProperty (&properties)[N]) const {
        for (const auto& property : properties)
            if (!add(vm, property)) return false;
        return true;
    }
};
PublishedPropertyTables layer_property_tables() { return {kinoko_layer_set_pair, kinoko_layer_get_pair}; }
PublishedPropertyTables layout_property_tables() { return {kinoko_layout_set_pair, kinoko_layout_get_pair}; }

struct LocalPropertyTables {
    SQVM* vm;
    kinoko::act::ScriptValueStorage setters{static_cast<int32_t>(OT_NULL)};
    kinoko::act::ScriptValueStorage getters{static_cast<int32_t>(OT_NULL)};
    PublishedPropertyTables tables{setters.data(), getters.data()};

    explicit LocalPropertyTables(SQVM* machine) : vm(machine) {}
    LocalPropertyTables(const LocalPropertyTables&) = delete;
    LocalPropertyTables& operator=(const LocalPropertyTables&) = delete;
    ~LocalPropertyTables() {
        kinoko_sqrat_release_pair(vm, getters.data());
        kinoko_sqrat_release_pair(vm, setters.data());
    }
};

enum class ViewKind { ordinary, chip_layout, map_layout };
bool define_view_properties(SQVM* vm, const int32_t* klass,
    const kinoko_native_view_property* properties, int32_t count, ViewKind kind = ViewKind::ordinary);

// Original 41E2C0/41E260 dispatch the native offset property accessors;
// 431650 is the original class type callback used by both registrations.
bool initialize_offset_property_class(SQVM* vm, const int32_t* klass,
                                      const int32_t* setters, const int32_t* getters,
                                      void* constructor, void* type_callback) {
    return kinoko_sqrat_initialize_class(vm, klass, setters, getters,
        constructor, reinterpret_cast<void*>(kinoko_native_property_get_callback),
        reinterpret_cast<void*>(kinoko_native_property_set_callback), type_callback) != 0;
}
bool initialize_native_property_class(SQVM* vm, const int32_t* klass,
                                      PublishedPropertyTables tables) {
    return initialize_offset_property_class(vm, klass, tables.setters, tables.getters,
        reinterpret_cast<void*>(kinoko_sqrat_no_constructor),
        reinterpret_cast<void*>(kinoko_native_class_weakref_callback));
}

// Typed wrapper around the existing source-backed Sqrat C boundary.
int32_t get_pair(void* object, const char* name, int32_t* output) {
    return kinoko_sqrat_get(object, name, output);
}
}

int32_t kinoko_publish_cact_layer_property(
    SQVM* vm, const char *name, int32_t offset,
    void* getter, void* setter)
{
    const auto tables = layer_property_tables();
    return tables.valid() && tables.add(vm, name, offset,
                                        getter, setter);
}

int32_t kinoko_publish_cact_layer_members(SQVM* vm, const int32_t* class_pair) {
    using namespace kinoko::act;
    constexpr PropertyAccess text{kinoko_cact_layer_get_string, kinoko_cact_layer_set_string};
    constexpr PropertyAccess integer{kinoko_cact_layer_get_int, kinoko_cact_layer_set_int};
    constexpr PropertyAccess flag{kinoko_cact_layer_get_bool, kinoko_cact_layer_set_bool};
    constexpr PropertyAccess number{kinoko_cact_layer_get_float, kinoko_cact_layer_set_float};
    constexpr PropertyAccess float_alias{kinoko_cact_layer_get_pointer_float, kinoko_cact_layer_set_pointer_float};
    constexpr PropertyAccess int_alias{kinoko_cact_layer_get_pointer_int, kinoko_cact_layer_set_pointer_int};

    constexpr auto flags = offsetof(LayerStorageRecord, visibility_flags);
    constexpr auto position = offsetof(LayerStorageRecord, position);
    constexpr auto previous = offsetof(LayerStorageRecord, previous_position);
    constexpr auto origin = offsetof(LayerStorageRecord, origin_bits);
    constexpr auto aliases = offsetof(LayerAssociationRecord, property_aliases);
    constexpr auto stride = sizeof(float);
    static constexpr OffsetProperty properties[] = {
        {"stName", offsetof(LayerStorageRecord, name), text},
        {"resourceID", offsetof(LayerAssociationRecord, resource_id), integer},
        {"layerID", offsetof(LayerAssociationRecord, layer_id), integer},
        {"parentID", offsetof(LayerAssociationRecord, parent_id), integer},
        {"visible", flags, flag},
        {"debugOnly", flags + 1, flag},
        {"dst_x", position, number},
        {"dst_y", position + stride, number},
        {"dst_z", position + 2 * stride, number},
        {"x", position, number},
        {"y", position + stride, number},
        {"z", position + 2 * stride, number},
        {"prev_x", previous, number},
        {"prev_y", previous + stride, number},
        {"prev_z", previous + 2 * stride, number},
        {"xPrev", previous, number},
        {"yPrev", previous + stride, number},
        {"zPrev", previous + 2 * stride, number},
        // Lifecycle operations preserve the raw float bits of ox/oy/oz.
        {"ox", origin, number},
        {"oy", origin + stride, number},
        {"oz", origin + 2 * stride, number},
        {"roll_x", aliases + offsetof(LayerPropertyAliases, rotation_x), float_alias},
        {"roll_y", aliases + offsetof(LayerPropertyAliases, rotation_y), float_alias},
        {"roll_z", aliases + offsetof(LayerPropertyAliases, rotation_z), float_alias},
        {"cor_x", aliases + offsetof(LayerPropertyAliases, rotation_pivot_x), float_alias},
        {"cor_y", aliases + offsetof(LayerPropertyAliases, rotation_pivot_y), float_alias},
        {"cor_z", aliases + offsetof(LayerPropertyAliases, rotation_pivot_z), float_alias},
        {"scale_x", aliases + offsetof(LayerPropertyAliases, scale_x), float_alias},
        {"scale_y", aliases + offsetof(LayerPropertyAliases, scale_y), float_alias},
        {"scale_z", aliases + offsetof(LayerPropertyAliases, scale_z), float_alias},
        {"cos_x", aliases + offsetof(LayerPropertyAliases, scale_pivot_x), float_alias},
        {"cos_y", aliases + offsetof(LayerPropertyAliases, scale_pivot_y), float_alias},
        {"cos_z", aliases + offsetof(LayerPropertyAliases, scale_pivot_z), float_alias},
        {"alpha", aliases + offsetof(LayerPropertyAliases, alpha), float_alias},
        {"blend", aliases + offsetof(LayerPropertyAliases, blend), int_alias},
        {"colorR", aliases + offsetof(LayerPropertyAliases, red), int_alias},
        {"colorG", aliases + offsetof(LayerPropertyAliases, green), int_alias},
        {"colorB", aliases + offsetof(LayerPropertyAliases, blue), int_alias}
    };

    const auto tables = layer_property_tables();
    if (!vm || !class_pair || class_pair[0] != OT_CLASS || !pair_data(class_pair) || !tables.ensure(vm))
        return 0;
    bool published = initialize_native_property_class(vm, class_pair, tables) && tables.add_all(vm, properties);
    // The three object slots are populated per instance, not via offsets.
    const ScriptValueStorage empty{static_cast<int32_t>(OT_NULL)};
    for (const auto* name : {"script", "layout", "resource"}) {
        if (!published) break;
        published = kinoko_sqrat_set_pair(vm, class_pair, name, empty.data()) != 0;
    }
    if (!published) tables.clear(vm);
    return published;
}

int32_t kinoko_publish_c2dlayout_properties(SQVM* vm, const int32_t* class_pair) {
    using kinoko::act::Layout2DRecord;
    constexpr PropertyAccess number{kinoko_c2dlayout_get_float, kinoko_c2dlayout_set_float};
    constexpr PropertyAccess integer{kinoko_c2dlayout_get_int, kinoko_c2dlayout_set_int};
    constexpr PropertyAccess color{kinoko_c2dlayout_get_int, kinoko_c2dlayout_set_color};
    static constexpr OffsetProperty properties[] = {
        {"roll_x", offsetof(Layout2DRecord, rotation.x), number},
        {"roll_y", offsetof(Layout2DRecord, rotation.y), number},
        {"roll_z", offsetof(Layout2DRecord, rotation.z), number},
        {"cor_x", offsetof(Layout2DRecord, rotation_pivot.x), number},
        {"cor_y", offsetof(Layout2DRecord, rotation_pivot.y), number},
        {"cor_z", offsetof(Layout2DRecord, rotation_pivot.z), number},
        {"scale_x", offsetof(Layout2DRecord, scale.x), number},
        {"scale_y", offsetof(Layout2DRecord, scale.y), number},
        {"scale_z", offsetof(Layout2DRecord, scale.z), number},
        {"cos_x", offsetof(Layout2DRecord, scale_pivot.x), number},
        {"cos_y", offsetof(Layout2DRecord, scale_pivot.y), number},
        // Unlike the layer alias, the layout publishes an uppercase S.
        {"coS_z", offsetof(Layout2DRecord, scale_pivot.z), number},
        {"alpha", offsetof(Layout2DRecord, alpha), number},
        {"blend", offsetof(Layout2DRecord, blend), integer},
        {"colorR", offsetof(Layout2DRecord, red), color},
        {"colorG", offsetof(Layout2DRecord, green), color},
        {"colorB", offsetof(Layout2DRecord, blue), color}
    };

    const auto tables = layout_property_tables();
    if (!vm || !class_pair || class_pair[0] != OT_CLASS || !pair_data(class_pair) || !tables.ensure(vm))
        return 0;
    const bool published = initialize_native_property_class(vm, class_pair, tables) && tables.add_all(vm, properties);
    if (!published) tables.clear(vm);
    return published;
}

int32_t kinoko_publish_c2dlayout_class(SQVM* vm, void* root) {
    const kinoko::act::RootClass klass(vm, root, "C2DLayout");
    if (!klass.valid()) return 0;
    if ((!klass.existing() || !layout_property_tables().valid()) &&
        !kinoko_publish_c2dlayout_properties(vm, klass.data()))
        return 0;
    if (!klass.publish()) return 0;
    kinoko_sqrat_assign_pair(vm, kinoko_layout_class_pair, klass.data());
    if (!klass.existing()) kinoko_trace_i32("act:c2dlayout-class", pair_data(klass.data()));
    return 1;
}

namespace {
template<class Publish>
int32_t register_root_class(SQVM* machine, Publish publish) {
    if (!machine) return static_cast<int32_t>(kinoko::graphics::error_argument);
    kinoko::act::ScriptRoot root(machine);
    const bool published = root && publish(machine, root.get());
    return published ? 0 : static_cast<int32_t>(kinoko::graphics::error_failure);
}
} // namespace

// Original 42B6D0 is a cdecl VM-only registration entry. The root-table
// registry used by the active binding owns the same class/property handles;
// do not create another decompiled map of Sqrat objects for this old caller.
extern "C" int32_t kinoko_register_c2dlayout_class(SQVM* machine) {
    return register_root_class(machine, [](SQVM* vm, void* root) {
        return kinoko_publish_c2dlayout_class(vm, root);
    });
}


intptr_t kinoko_cact_associate_resource(SQVM* vm)
{
    KinokoActLayer* layer = nullptr; KinokoActResource* resource = nullptr;
    int32_t result = (int32_t)kinoko::graphics::error_failure;
    if (sq_getinstanceup(vm, 1, (SQUserPointer*)(&layer), nullptr) >= 0 && layer != 0 &&
        sq_getinstanceup(vm, 2, (SQUserPointer*)(&resource), nullptr) >= 0 && resource != 0) {
        /* 424210 -> 4252E0 -> 41EF20: change only the resource and its ID. */
        const kinoko::native::RecordView<kinoko::act::LayerAssociationRecord> fields(layer);
        fields.set(&kinoko::act::LayerAssociationRecord::resource, resource);
        fields.set(&kinoko::act::LayerAssociationRecord::resource_id, ResourcePublicationView(resource).get(&ResourcePublicationRecord::id));
        kinoko::script::diagnostic_name("act:associate-layer", kinoko_string_data(
            kinoko::act::LayerStorageView(layer).bytes(&kinoko::act::LayerStorageRecord::name)));
        kinoko::script::diagnostic_name("act:associate-resource", kinoko_string_data(ResourcePublicationView(resource).bytes(&ResourcePublicationRecord::name)));
        result = 0;
    }
    sq_pushinteger(vm, result);
    return 1;
}

intptr_t kinoko_resource_load_texture(SQVM* vm) {
    KinokoActResource* resource = nullptr;
    const SQChar *prefix = nullptr;
    if (SQ_FAILED(sq_getinstanceup(vm, 1, reinterpret_cast<SQUserPointer *>(&resource), nullptr)) ||
        !resource || sq_gettop(vm) < 2) return 0;
    if (sq_gettype(vm, 2) != OT_NULL &&
        SQ_FAILED(sq_getstring(vm, 2, &prefix))) return 0;
    // 44FD20 forwards through virtual slot +40, retaining derived behavior.
    const int32_t result = kinoko::act::ResourceMethods(resource).load(prefix);
    sq_pushbool(vm, (result & 0xff) != 0);
    return 1;
}

int32_t kinoko_publish_texture_resource_class(SQVM* vm, void* root,
    const char *name, int32_t out[sizeof(HSQOBJECT)/sizeof(int32_t)]) {
    using R = kinoko::act::TextureResource;
    static const kinoko_native_view_property properties[] = {
        {"resourceID", offsetof(R, id), 0}, {"stName", offsetof(R, name), 4},
        {"image_width", offsetof(R, width), 0}, {"image_height", offsetof(R, height), 0},
        {"src_x", offsetof(R, source_x), 1}, {"src_y", offsetof(R, source_y), 1},
        {"src_width", offsetof(R, source_width), 1}, {"src_height", offsetof(R, source_height), 1}
    };
    return kinoko::act::publish_root_class(vm, root, name, out, [vm](const int32_t* klass) {
        return define_view_properties(vm, klass, properties, std::size(properties)) &&
            kinoko_sqrat_set_native_closure(vm, klass, "LoadTexture", kinoko_resource_load_texture, nullptr, 0);
    });
}

int32_t kinoko_publish_cact_resource2d_class(SQVM* vm, void* root) {
    if (!vm || !root) return 0;
    int32_t klass[sizeof(HSQOBJECT)/sizeof(int32_t)] = { static_cast<int32_t>(OT_NULL), 0 };
    const auto ok = kinoko_publish_texture_resource_class(vm, root, "CActResource2D", klass);
    if (ok) {
        kinoko_sqrat_assign_pair(vm, kinoko_resource2d_class_pair, klass);
        kinoko_resource2d_class_published = 1;
    }
    kinoko_sqrat_release_pair(vm, klass);
    return ok;
}

extern "C" int32_t kinoko_register_texture_resource_class(SQVM* machine) {
    return register_root_class(machine, [](SQVM* vm, void* root) {
        return kinoko_publish_cact_resource2d_class(vm, root);
    });
}


extern "C" int32_t kinoko_register_render_target_class(SQVM* machine) {
    return register_root_class(machine, [](SQVM* vm, void* root) {
        int32_t klass[sizeof(HSQOBJECT)/sizeof(int32_t)] = {static_cast<int32_t>(OT_NULL), 0};
        const auto ok = kinoko_publish_texture_resource_class(vm, root, "CActRenderTarget", klass);
        kinoko_sqrat_release_pair(vm, klass);
        return ok;
    });
}


extern "C" int32_t __fastcall kinoko_method_register_texture_resource(void*, void *, SQVM* vm) {
    return kinoko_register_texture_resource_class(vm);
}
extern "C" int32_t __fastcall kinoko_method_register_render_target(void*, void *, SQVM* vm) {
    return kinoko_register_render_target_class(vm);
}

int32_t kinoko_publish_cact_layer_class(SQVM* vm, void* root) {
    const kinoko::act::RootClass klass(vm, root, "CActLayer");
    if (!klass.valid()) return 0;
    if (klass.existing()) return 1;

    kinoko::act::LayerObjectRecord wrapper{
        kinoko_act_host_symbols()->sq_object_vtable, vm, pair_storage(klass.data()), 0, {}};
    void* method[] = {reinterpret_cast<void*>(kinoko_act_layer_associate_method), nullptr};
    if (!kinoko_sqrat_bind_object_function(&wrapper, "AssociateResource", method, sizeof(method),
            reinterpret_cast<void*>(kinoko_cact_associate_resource), 0) ||
        !kinoko_publish_cact_layer_members(vm, klass.data()) || !klass.publish())
        return 0;
    kinoko_trace_i32("act:cact-layer-class", pair_data(klass.data()));
    return 1;
}

// Original VM-only CActLayer class registration (41EFF0). Game instance
// publication still lives in its register method; only the class setup is shared.
extern "C" int32_t kinoko_register_cact_layer_class(SQVM* machine) {
    return register_root_class(machine, [](SQVM* vm, void* root) {
        return kinoko_publish_cact_layer_class(vm, root);
    });
}


int32_t kinoko_publish_acting_player_properties(SQVM* vm, const int32_t* class_pair) {
    using namespace kinoko::act;
    constexpr PropertyAccess access{kinoko_acting_player_get_property, kinoko_acting_player_set_property};
    constexpr auto aliases = offsetof(RuntimeRecord, stage_properties);
    static constexpr OffsetProperty properties[] = {
        {"staging", offsetof(RuntimeRecord, stage_active), access},
        {"marginLeft", aliases + offsetof(StagePropertyAliases, margin_left), access},
        {"marginRight", aliases + offsetof(StagePropertyAliases, margin_right), access},
        {"marginTop", aliases + offsetof(StagePropertyAliases, margin_top), access},
        {"marginBottom", aliases + offsetof(StagePropertyAliases, margin_bottom), access},
        {"offsetX", aliases + offsetof(StagePropertyAliases, offset_x), access},
        {"offsetY", aliases + offsetof(StagePropertyAliases, offset_y), access},
        {"visible", aliases + offsetof(StagePropertyAliases, visible), access},
        {"resolutionMs", aliases + offsetof(StagePropertyAliases, resolution_ms), access},
        {"screenWidth", aliases + offsetof(StagePropertyAliases, screen_width), access},
        {"screenHeight", aliases + offsetof(StagePropertyAliases, screen_height), access},
        {"stName", aliases + offsetof(StagePropertyAliases, name), access}
    };

    ScriptValueStorage getters{static_cast<int32_t>(OT_NULL)}, setters{static_cast<int32_t>(OT_NULL)};
    const PublishedPropertyTables tables{setters.data(), getters.data()};
    const bool published = kinoko_sqrat_new_table(vm, tables.getters) &&
                           kinoko_sqrat_new_table(vm, tables.setters) &&
                           initialize_offset_property_class(vm, class_pair, tables.setters, tables.getters, nullptr, nullptr) &&
                           tables.add_all(vm, properties);
    kinoko_sqrat_release_pair(vm, tables.getters);
    kinoko_sqrat_release_pair(vm, tables.setters);
    return published;
}

namespace {
struct DynamicLayerDelete {
    void operator()(unsigned char* layer) const noexcept {
        kinoko_act_layer_clear(reinterpret_cast<KinokoActLayer*>(layer));
        std::free(layer);
    }
};
struct LocalScriptObject {
    kinoko::act::LayerObjectRecord object;
    explicit LocalScriptObject(SQVM* vm)
        : object{kinoko_act_host_symbols()->sq_object_vtable, vm, {static_cast<int32_t>(OT_NULL)}, 0, {}} {}
    LocalScriptObject(const LocalScriptObject&) = delete;
    LocalScriptObject& operator=(const LocalScriptObject&) = delete;
    ~LocalScriptObject() { kinoko_sqrat_release_pair(object.vm, data()); }
    int32_t* data() noexcept { return object.value.data(); }
};

// 451F30: inactive players return zero, while an absent layer returns -1.
int32_t get_layer_order(KinokoActRuntime* player, KinokoActLayer* layer) {
    if (!player || !kinoko::native::RecordView<kinoko::act::RuntimeRecord>(player).get(&kinoko::act::RuntimeRecord::stage_active)) return 0;
    const auto holder = kinoko::native::RecordView<kinoko::act::RuntimeRecord>(player).get(&kinoko::act::RuntimeRecord::active_holder);
    auto* act = holder ? holder->document : nullptr;
    if (!act) return -1;
    const auto span = kinoko::act::DocumentView(act).get(&kinoko::act::DocumentRecord::layers);
    return kinoko::act::find_layer_order(span, layer);
}

// 451F80/455990/455A20/455C40. A swap rebuilds child vectors, then flattens
// roots in preorder; exchanging only the two slots breaks hierarchy ordering.
bool swap_layers(KinokoActRuntime* player, int32_t first, int32_t second) {
    if (!player) return false;
    kinoko::runtime::Lock lock(kinoko::native::RecordView<kinoko::act::RuntimeRecord>(player).get(&kinoko::act::RuntimeRecord::lock));
    if (!kinoko::native::RecordView<kinoko::act::RuntimeRecord>(player).get(&kinoko::act::RuntimeRecord::stage_active)) return false;
    const auto holder = kinoko::native::RecordView<kinoko::act::RuntimeRecord>(player).get(&kinoko::act::RuntimeRecord::active_holder);
    auto* act = holder ? holder->document : nullptr;
    if (!act) return false;
    const auto span = kinoko::act::DocumentView(act).get(&kinoko::act::DocumentRecord::layers);
    int32_t count = 0;
    if (!kinoko::act::checked_layer_count(span, count)) return false;
    if (first<0 || second<0 || first>=count ||
        second>=count || first==second) return false;
    std::vector<KinokoActLayer*> layers;
    layers.reserve(count);
    for (int32_t i=0;i<count;++i) layers.push_back(kinoko::act::layer_at(span, i));
    std::map<KinokoActLayer*,size_t> index;
    for (size_t i=0;i<layers.size();++i)
        if (!layers[i] || !index.emplace(layers[i],i).second) return false;
    // Bound malformed parent chains before traversing them. Valid ACT trees
    // preserve the original ancestor rejection in both directions.
    for (const auto layer: layers) {
        auto parent = kinoko::native::RecordView<kinoko::act::LayerAssociationRecord>(layer).get(&kinoko::act::LayerAssociationRecord::parent);
        size_t depth=0;
        while (parent) {
            if (!index.count(parent) || ++depth>layers.size()) return false;
            if ((layer==layers[first] && parent==layers[second]) ||
                (layer==layers[second] && parent==layers[first])) return false;
            parent=kinoko::native::RecordView<kinoko::act::LayerAssociationRecord>(parent).get(&kinoko::act::LayerAssociationRecord::parent);
        }
    }
    std::swap(layers[first],layers[second]);
    std::map<KinokoActLayer*,std::vector<KinokoActLayer*>> children;
    std::vector<KinokoActLayer*> roots, ordered, pending;
    for (const auto layer: layers) {
        const auto parent=kinoko::native::RecordView<kinoko::act::LayerAssociationRecord>(layer).get(&kinoko::act::LayerAssociationRecord::parent);
        if (parent) children[parent].push_back(layer);
        else roots.push_back(layer);
    }
    pending.assign(roots.rbegin(),roots.rend());
    ordered.reserve(layers.size());
    while (!pending.empty()) {
        const auto layer=pending.back(); pending.pop_back();
        ordered.push_back(layer);
        const auto found=children.find(layer);
        if (found!=children.end())
            pending.insert(pending.end(),found->second.rbegin(),found->second.rend());
    }
    // Prepare every replacement before publishing any hierarchy mutation.
    std::map<KinokoActLayer*,std::unique_ptr<kinoko::ActArray>> replacements;
    for (const auto layer: layers) {
        auto values=std::make_unique<kinoko::ActArray>();
        const auto found=children.find(layer);
        if(found!=children.end()) values->assign(found->second.begin(), found->second.end());
        replacements.emplace(layer,std::move(values));
    }
    for(auto& entry:replacements)
        kinoko::replace_act_array(kinoko::native::RecordView<kinoko::act::LayerAssociationRecord>(entry.first).bytes(&kinoko::act::LayerAssociationRecord::children), std::move(entry.second));
    std::memcpy(span.begin, ordered.data(), ordered.size()*sizeof(KinokoActLayer*));
    return true;
}

intptr_t get_layer_order_native(SQVM* vm) {
    KinokoActRuntime* player=nullptr; KinokoActLayer* layer=nullptr;
    if (SQ_FAILED(sq_getinstanceup(vm,1,reinterpret_cast<SQUserPointer*>(&player),nullptr)) ||
        SQ_FAILED(sq_getinstanceup(vm,2,reinterpret_cast<SQUserPointer*>(&layer),nullptr)))
        return sq_throwerror(vm,"invalid GetLayerOrder arguments");
    sq_pushinteger(vm,get_layer_order(player, layer));
    return 1;
}
intptr_t swap_layers_native(SQVM* vm) {
    KinokoActRuntime* player=nullptr;
    SQInteger first=0, second=0;
    if (SQ_FAILED(sq_getinstanceup(vm,1,reinterpret_cast<SQUserPointer*>(&player),nullptr)) ||
        SQ_FAILED(sq_getinteger(vm,2,&first)) ||
        SQ_FAILED(sq_getinteger(vm,3,&second)))
        return sq_throwerror(vm,"invalid SwapLayer arguments");
    try {
        sq_pushbool(vm,swap_layers(player, first, second));
        return 1;
    } catch (...) { return sq_throwerror(vm,"SwapLayer allocation failed"); }
}

intptr_t find_first_native(SQVM* vm) {
    KinokoActRuntime *player=nullptr;
    const SQChar* pattern=nullptr;
    if (SQ_FAILED(sq_getinstanceup(vm,1,reinterpret_cast<SQUserPointer*>(&player),nullptr)) ||
        SQ_FAILED(sq_getstring(vm,2,&pattern)))
        return sq_throwerror(vm,"invalid FindFirstFile arguments");
    sq_pushinteger(vm,kinoko_act_find_first(player,pattern));
    return 1;
}
enum class FindOperation { Next, Close, Name };
template<FindOperation operation> intptr_t find_by_id_native(SQVM* vm) {
    KinokoActRuntime *player=nullptr;
    SQInteger id=0;
    if (SQ_FAILED(sq_getinstanceup(vm,1,reinterpret_cast<SQUserPointer*>(&player),nullptr)) ||
        SQ_FAILED(sq_getinteger(vm,2,&id)))
        return sq_throwerror(vm,"invalid file enumeration arguments");
    if constexpr (operation==FindOperation::Name)
        sq_pushstring(vm,kinoko_act_find_name(player,id),-1);
    else if constexpr (operation==FindOperation::Close)
        sq_pushbool(vm,kinoko_act_find_close(player,id));
    else sq_pushbool(vm,kinoko_act_find_next(player,id));
    return 1;
}

// Original 4517C0. Native RAII replaces the old auto_ptr temporaries and the
// source-backed Sqrat bridge replaces Object/GetSlot/RootTable emulation.
template<bool string_layout> KinokoActLayer* create_layer(KinokoActRuntime* player, const char* name) {
    if (!player || !name) return 0;
    using namespace kinoko::act;
    const kinoko::native::RecordView<RuntimeRecord> runtime(player);
    const std::lock_guard lock(*runtime.get(&RuntimeRecord::lock));
    if (!runtime.get(&RuntimeRecord::stage_active)) return nullptr;
    auto* holder = runtime.get(&RuntimeRecord::active_holder);
    auto* act = holder ? holder->document : nullptr;
    auto* vm = runtime.get(&RuntimeRecord::vm);
    if (!act || !vm) return 0;
    LocalScriptObject parent(vm);
    LayerObjectRecord root{nullptr, vm, runtime.get(&RuntimeRecord::environment), 0, {}};
    if (!get_pair(&root, kinoko_string_data(runtime.bytes(&RuntimeRecord::name)), parent.object.value.data()) ||
        parent.object.value[0] != OT_TABLE) return 0;
    kinoko::memory::Allocation<unsigned char> storage(static_cast<unsigned char*>(std::calloc(1,sizeof(kinoko::act::LayerStorageRecord))));
    if (!storage || !kinoko_act_layer_initialize(reinterpret_cast<KinokoActLayer*>(storage.get()), vm)) return 0;
    std::unique_ptr<unsigned char,DynamicLayerDelete> owned(storage.release());
    auto* layer = reinterpret_cast<KinokoActLayer*>(owned.get());
    const LayerStorageView record(layer);
    kinoko::legacy::StringView(record.bytes(&LayerStorageRecord::name)).assign(name, static_cast<uint32_t>(std::strlen(name)));
    kinoko::memory::Allocation<KeyRecord> key(static_cast<KeyRecord*>(std::calloc(1,sizeof(KeyRecord))));
    const auto clear_layout=[](unsigned char* value) {
        if constexpr(string_layout) kinoko_method_destroy_string_layout(reinterpret_cast<KinokoStringLayout*>(value),nullptr);
        else std::free(value);
    };
    unsigned char* layout_storage=nullptr;
    if constexpr(string_layout) layout_storage=reinterpret_cast<unsigned char*>(kinoko_create_string_layout());
    else {
        layout_storage=static_cast<unsigned char*>(std::calloc(1,sizeof(Layout2DRecord)));
        if(layout_storage) kinoko_construct_c2dlayout(reinterpret_cast<KinokoActLayout*>(layout_storage));
    }
    if(!layout_storage) return 0;
    std::unique_ptr<unsigned char,decltype(clear_layout)> layout(layout_storage,clear_layout);
    if (!key) return 0;
    key->methods = kinoko_act_host_symbols()->key_vtable;
    key->script_name.capacity = 15;
    if (!kinoko_act_append_list(record.bytes(&LayerStorageRecord::keys), key.get())) return 0;
    key->layout = reinterpret_cast<KinokoActLayout*>(layout.release());
    auto* native_layout = key->layout;
    key.release();
    record.view(&LayerStorageRecord::keys).set(&LayerListRecord::count, int32_t{1});
    const DocumentView document(act);
    const auto layers = document.get(&DocumentRecord::layers);
    int32_t count = 0;
    if (!checked_layer_count(layers, count) || count >= 0x10000) return 0;
    int32_t maximum = -1;
    for (int32_t i=0; i<count; ++i) {
        auto* old_layer = layer_at(layers, i);
        if (old_layer) maximum = std::max(maximum, LayerStorageView(old_layer).view(&LayerStorageRecord::association).get(&LayerAssociationRecord::layer_id));
    }
    record.view(&LayerStorageRecord::association).set(&LayerAssociationRecord::layer_id, maximum < 0 ? 1 : static_cast<int32_t>(static_cast<uint32_t>(maximum)+1));
    kinoko_act_array_append(document.bytes(&DocumentRecord::layers), layer);
    owned.release(); // ACT owns the layer before either publication callback.
    if constexpr(string_layout) kinoko_method_set_string_layer(reinterpret_cast<KinokoStringLayout*>(native_layout), nullptr, layer);
    else kinoko_method_layout_set_layer(native_layout, nullptr, layer);
    kinoko_method_register_act_layer(layer, nullptr, &parent.object, 0);
    if constexpr(string_layout) kinoko_method_register_string_layout(reinterpret_cast<KinokoStringLayout*>(native_layout), nullptr);
    else kinoko_method_register_layout(native_layout, nullptr);
    return layer;
}
// Original 452010 stores the borrowed native instance in player+76. The
// decompiled 4556C0 thunk lost the member call and returned conversion status.
// Original instance conversion initializes a null argument to zero, allowing
// SetRenderTarget(null) to select the default target again.
intptr_t set_render_target_native(SQVM* vm) {
    SQUserPointer player = nullptr, target = nullptr;
    const auto machine = vm;
    if (SQ_FAILED(sq_getinstanceup(machine, 1, &player, nullptr)) || !player)
        return sq_throwerror(machine, "invalid SetRenderTarget receiver");
    sq_getinstanceup(machine, 2, &target, nullptr);
    kinoko::native::RecordView<kinoko::act::RuntimeRecord>(player).set(
        &kinoko::act::RuntimeRecord::render_target, static_cast<KinokoActResource*>(target));
    sq_pushbool(machine, SQTrue);
    return 1;
}
template<bool string_layout> intptr_t create_layer_native(SQVM* vm) {
    KinokoActRuntime* player = nullptr;
    const SQChar* name = nullptr;
    if (SQ_FAILED(sq_getinstanceup(vm,1,reinterpret_cast<SQUserPointer*>(&player),nullptr)) ||
        SQ_FAILED(sq_getstring(vm,2,&name))) return sq_throwerror(vm, "invalid CreateLayer arguments");
    try {
        LocalScriptObject root(vm), klass(vm);
        const auto root_value = kinoko::script::upstream::sqrat_root(vm);
        std::memcpy(root.object.value.data(), &root_value, sizeof(root_value));
        if (!kinoko_publish_cact_layer_class(vm, &root.object) ||
            !get_pair(&root.object, "CActLayer", klass.object.value.data()))
            return sq_throwerror(vm, "CActLayer class is unavailable");
        const auto layer = create_layer<string_layout>(player,name);
        const auto type = kinoko::memory::load<HSQOBJECT>(klass.object.value.data());
        if (!kinoko::script::upstream::sqrat_push_instance(vm,type,layer))
            return sq_throwerror(vm, "CActLayer class is unavailable");
        return 1;
    } catch (...) { return sq_throwerror(vm, "CreateLayer allocation failed"); }
}
}

int32_t kinoko_publish_acting_player_class(SQVM* vm, void* root) {
    const kinoko::act::RootClass klass(vm, root, "ActingPlayer");
    if (!klass.valid()) return 0;
    if (!klass.existing()) {
        const kinoko::script::ObjectStorage object{vm, kinoko::script::pair::read(klass.data())};
        const auto member = [&](const char* name, auto target, SQFUNCTION wrapper) {
            return kinoko_sqplus_register_actor_method(vm, &object, name, reinterpret_cast<void*>(target), wrapper, 0);
        };
        const auto native = [&](const char* name, SQFUNCTION callback) {
            return kinoko_sqrat_set_native_closure(vm, klass.data(), name, callback, nullptr, 0);
        };
        if (!member("SetCurrentTime", kinoko_act_set_current_time, kinoko_sqrat_call_integer1) ||
            !member("IncrementFrame", kinoko_act_increment_frame, kinoko_sqrat_call_integer0) ||
            !member("GetCurrentTime", kinoko_act_get_current_time, kinoko_sqrat_call_integer0) ||
            !member("GetCurrentFrame", kinoko_act_get_current_frame, kinoko_sqrat_call_integer0) ||
            !member("BeginStage", kinoko_method_begin_stage, kinoko_sqrat_call_integer1) ||
            !member("EndStage", kinoko_act_end_stage, kinoko_sqrat_call_integer0) ||
            !native("CreateLayer2D", create_layer_native<false>) ||
            !native("CreateLayerString", create_layer_native<true>) ||
            !native("GetLayerOrder", get_layer_order_native) ||
            !native("SwapLayer", swap_layers_native) ||
            !member("BitBlt", kinoko_method_act_bitblt, kinoko_native_draw_member_callback) ||
            !native("SetRenderTarget", set_render_target_native) ||
            !native("FindFirstFile", find_first_native) ||
            !native("FindNextFile", find_by_id_native<FindOperation::Next>) ||
            !native("FindClose", find_by_id_native<FindOperation::Close>) ||
            !native("GetFindFileName", find_by_id_native<FindOperation::Name>) ||
            !member("timeGetTime", kinoko_simulation_milliseconds, kinoko_sqrat_call_integer0) ||
            !member("Sleep", kinoko_act_sleep, kinoko_native_integer_member_callback) ||
            !member("SleepTo", kinoko_act_sleep_to, kinoko_native_integer_member_callback) ||
            !member("Suspend", kinoko_act_suspend, kinoko_native_nullary_member_callback) ||
            !member("Resume", kinoko_act_resume, kinoko_native_nullary_member_callback) ||
            !kinoko_publish_acting_player_properties(vm, klass.data()) || !klass.publish())
            return 0;
    }
    // This cache borrows the root slot. A failed registration must leave the
    // previous class intact when the temporary external reference goes away.
    copy_pair(kinoko_acting_player_class_pair, klass.data());
    return 1;
}

int32_t kinoko_publish_acting_player(SQVM* vm,
                                             const int32_t *act_pair,
                                             const char *name,
                                             KinokoActRuntime* player_ptr,
                                             int32_t out_pair[sizeof(HSQOBJECT)/sizeof(int32_t)])
{
    int32_t base;
    int32_t result;
    SQObjectPtr* instance_slot;
    int32_t actual[sizeof(HSQOBJECT)/sizeof(int32_t)] = { static_cast<int32_t>(OT_NULL), 0 };
    kinoko::act::LayerObjectRecord object_wrapper{kinoko_act_host_symbols()->sq_root_vtable, nullptr, {static_cast<int32_t>(OT_NULL), 0}, 1, {}};

    if (vm == 0 || act_pair == nullptr || name == nullptr || out_pair == nullptr ||
        kinoko_acting_player_class_pair[0] != OT_CLASS || pair_data(kinoko_acting_player_class_pair) == 0)
        return 0;
    kinoko::script::diagnostic_name("act:pair-name", name);
    kinoko_trace_i32("act:pair-act", pair_data(act_pair));
    kinoko::script::diagnostic_name("act:acting-name", name);
    kinoko_trace_i32("act:acting-resource", kinoko::script::diagnostic_address(player_ptr));
    kinoko_trace_i32("act:acting-class-type", kinoko_acting_player_class_pair[0]);
    kinoko_trace_i32("act:acting-class-data", pair_data(kinoko_acting_player_class_pair));
    kinoko::script::pair::reset(out_pair);
    base = sq_gettop(vm);
    sq_pushobject(vm, kinoko::script::pair::read(act_pair));
    sq_pushstring(vm, name, -1);
    sq_pushobject(vm, kinoko::script::pair::read(kinoko_acting_player_class_pair));
    if (sq_createinstance(vm, -1) < 0) {
        kinoko_sqrat_trim_stack(vm, base);
        return 0;
    }
    sq_remove(vm, -2);
    instance_slot = kinoko_sq_get_up(vm, -1);
    kinoko_trace_i32("act:acting-instance-slot", kinoko::script::diagnostic_address(instance_slot));
    kinoko_trace_i32("act:acting-instance-type",
                     instance_slot != 0 ? static_cast<int32_t>(sq_type(*instance_slot)) : 0);
    kinoko_trace_i32("act:acting-instance-data",
                     instance_slot != 0 ? kinoko::script::data_bits(*instance_slot) : 0);
    if (instance_slot != 0 &&
        sq_type(*instance_slot) == OT_INSTANCE &&
        _instance(*instance_slot) != nullptr) {
        auto* instance = _instance(*instance_slot);
        kinoko_trace_i32("act:acting-instance-class",
                         kinoko::script::diagnostic_address(instance->_class));
        kinoko_trace_i32("act:acting-instance-user-before",
                         kinoko::script::diagnostic_address(instance->_userpointer));
    }
    if (sq_setinstanceup(vm, -1, player_ptr) < 0) {
        kinoko_sqrat_trim_stack(vm, base);
        return 0;
    }
    if (instance_slot != 0 &&
        sq_type(*instance_slot) == OT_INSTANCE &&
        _instance(*instance_slot) != nullptr) {
        auto* instance = _instance(*instance_slot);
        kinoko_trace_i32("act:acting-instance-class-after",
                         kinoko::script::diagnostic_address(instance->_class));
        kinoko_trace_i32("act:acting-instance-user-after",
                         kinoko::script::diagnostic_address(instance->_userpointer));
    }
    kinoko::script::pair::capture(vm, -1, out_pair);
    kinoko_sqrat_retain_pair(vm, out_pair);
    result = sq_newslot(vm, -3, ((0) != 0));
    if (std::strcmp(name, "pl") == 0 || std::strcmp(name, "player") == 0) {
        kinoko::script::diagnostic_name("act:acting-read-name", name);
        object_wrapper.vm = vm;
        copy_pair(object_wrapper.value, act_pair);
        if (get_pair(&object_wrapper, name, actual)) {
            kinoko_trace_i32("act:acting-read-type", actual[0]);
            kinoko_trace_i32("act:acting-read-data", pair_data(actual));
            if (actual[0] == OT_INSTANCE && pair_data(actual) != 0) {
                kinoko_trace_i32("act:acting-read-class",
                                 kinoko::script::diagnostic_address(_instance(kinoko::script::pair::read(actual))->_class));
                kinoko_trace_i32("act:acting-read-user",
                                 kinoko::script::diagnostic_address(_instance(kinoko::script::pair::read(actual))->_userpointer));
            }
            kinoko_sqrat_release_pair(vm, actual);
        } else {
            kinoko_trace("act:acting-read-failed");
        }
    }
    kinoko_trace_i32("act:pair-act-after", pair_data(act_pair));
    kinoko_sqrat_trim_stack(vm, base);
    return result >= 0 && out_pair[0] == OT_INSTANCE;
}

int32_t kinoko_execute_act_source_script(SQVM* vm, void* script_ptr, const int32_t* environment_pair) {
    if (!vm || !script_ptr || !environment_pair) return 0;
    using namespace kinoko::act;
    const ScriptStorageView script(script_ptr);
    const auto* source = static_cast<const char*>(script.get(&ScriptStorageRecord::bytes));
    const auto size = static_cast<int32_t>(script.get(&ScriptStorageRecord::size));
    if (!source || size <= 0 || size > 0x1000000) return 0;
    return kinoko_sq_compile_act_source(vm, source, static_cast<int32_t>(strnlen(source, size)), environment_pair);
}

int32_t kinoko_execute_act_callback(void* script_ptr, int32_t offset, const char* trace_label) {
    if (!script_ptr) return 0;
    // The callback offset is an existing dispatch parameter (Init/Update/OnCreate).
    auto* slot = static_cast<unsigned char*>(script_ptr) + offset;
    const auto callback = kinoko::memory::load<kinoko::act::ActCallbackRecord>(slot);
    kinoko_trace_i32("act:callback-offset", offset);
    kinoko_trace_i32("act:callback-vm", kinoko::script::diagnostic_address(callback.vm));
    kinoko_trace_i32("act:callback-type", callback.closure[0]);
    kinoko_trace_i32("act:callback-data", pair_data(callback.closure));
    if (!callback.vm || callback.closure[0] == static_cast<int32_t>(OT_NULL) || !pair_data(callback.closure)) return 0;
    if (trace_label) kinoko_trace(trace_label);
    const auto result = kinoko_sqrat_invoke_callback(slot);
    kinoko_trace_i32("act:callback-result", result);
    return result;
}

namespace {
// 51B924 maps the script environment's object pointer to CActScript. Original
// insert is unique; re-registering an environment does not replace its owner.
std::map<intptr_t, void*> act_script_owners;
void refresh_act_script_callbacks(SQVM* vm, void* script, const int32_t *environment) {
    kinoko::act::LayerObjectRecord wrapper{kinoko_sqrat_object_vtable(), vm, pair_storage(environment), 0, {}};
    kinoko_copy_act_callback(vm, script, offsetof(kinoko::act::ScriptStorageRecord,initialize), &wrapper, "Init");
    kinoko_copy_act_callback(vm, script, offsetof(kinoko::act::ScriptStorageRecord,update), &wrapper, "Update");
    kinoko_copy_act_callback(vm, script, offsetof(kinoko::act::ScriptStorageRecord, on_create), &wrapper, "OnCreate");
}
}

extern "C" void kinoko_forget_act_script(void* script) {
    for (auto entry = act_script_owners.begin(); entry != act_script_owners.end();) {
        if (entry->second == script) entry = act_script_owners.erase(entry);
        else ++entry;
    }
}

int32_t kinoko_compile_act_file(SQVM* vm, const char *path, const int32_t *environment) {
    if (!vm || !path || !environment || environment[0] == OT_NULL) return 0;
    KinokoArchiveReader *reader = nullptr;
    try {
        std::string resolved(path);
        const char *extension = kinoko_string_data(&kinoko_act_script_extension);
        if (extension && *extension) {
            const auto dot = resolved.rfind('.');
            if (dot != std::string::npos) resolved = resolved.substr(0, dot) + extension;
        }
        if (!kinoko_reader_open(&reader, resolved.c_str())) {
            if (reader) kinoko_reader_close(reader);
            return 0;
        }
        const uint32_t size = kinoko_reader_size(reader);
        if (size > 0x1000000) {
            kinoko_reader_close(reader);
            return 0;
        }
        std::vector<unsigned char> buffer(static_cast<size_t>(size) + 1, 0);
        const bool read = !size || kinoko_reader_read_exact(reader, buffer.data(), size);
        kinoko_reader_close(reader);
        reader = 0;
        if (!read) return 0;
        kinoko::act::ScriptStorageRecord script{};
        script.bytes = buffer.data(); script.size = size;
        const bool compiled = size >= 2 && buffer[0] == 0xfa && buffer[1] == 0xfa;
        const bool ok = compiled ? kinoko_execute_act_file_bytecode(vm, &script, environment)
            : kinoko_sq_compile_act_source(vm, reinterpret_cast<const char*>(buffer.data()), static_cast<int32_t>(strnlen(reinterpret_cast<const char*>(buffer.data()), size)), environment);
        if (!ok) return 0;
        const auto owner = act_script_owners.find(pair_data(environment));
        if (owner != act_script_owners.end()) refresh_act_script_callbacks(vm, owner->second, environment);
        return 1;
    } catch (...) {
        if (reader) kinoko_reader_close(reader);
        return 0;
    }
}

intptr_t kinoko_local_compile_file_native(SQVM* vm) {
    const SQChar *path = nullptr;
    int32_t environment[sizeof(HSQOBJECT)/sizeof(int32_t)] = {static_cast<int32_t>(OT_NULL), 0};
    if (sq_gettop(vm) < 2 || SQ_FAILED(sq_getstring(vm, 2, &path))) return 0;
    if (sq_gettop(vm) >= 3)
        kinoko::script::pair::capture(vm, 3, environment);
    sq_pushbool(vm, kinoko_compile_act_file(vm, path, environment));
    return 1;
}

int32_t kinoko_publish_act_script_constants(SQVM* vm, const int32_t *environment)
{
    static const char *const names[] = {
        "BLEND_NORMAL", "BLEND_ALPHA", "BLEND_ADD", "BLEND_SUB",
        "BLEND_MULTI", "BLEND_INVERT"
    };
    kinoko::act::LayerObjectRecord object{kinoko_act_host_symbols()->sq_object_vtable, vm, pair_storage(environment), 0, {}};
    int32_t user[sizeof(HSQOBJECT)/sizeof(int32_t)] = {static_cast<int32_t>(OT_NULL), 0};
    int32_t have_user = get_pair(&object, "u", user);
    int32_t needs_user = !have_user || user[0] == static_cast<int32_t>(OT_NULL);
    kinoko_sqrat_release_pair(vm, user);
    /* 416056..41605F passes the same Sqrat &object as source and destination. */
    if (needs_user && !kinoko_sqrat_set_pair(vm, environment, "u", environment))
        return 0;
    /* 415FD0:4160DC installs these in the script environment before loading. */
    for (int32_t value = 0; value < 6; ++value) {
        if (!kinoko_sqrat_bind_int(vm, environment, names[value], value))
            return 0;
    }
    return kinoko_sqrat_set_native_closure(vm, environment, "CompileFile", kinoko_local_compile_file_native, nullptr, 0);
}

extern "C" int32_t kinoko_register_act_script(void* script, void* object) {
    using namespace kinoko::act;
    if (!script || !object) return static_cast<int32_t>(kinoko::graphics::error_failure);
    const LayerObjectView wrapper(object);
    const auto* environment = reinterpret_cast<const int32_t*>(wrapper.bytes(&LayerObjectRecord::value));
    if (environment[0] == static_cast<int32_t>(OT_NULL)) return static_cast<int32_t>(kinoko::graphics::error_failure);
    auto* vm = wrapper.get(&LayerObjectRecord::vm);
    if (!vm || !kinoko_publish_act_script_constants(vm, environment)) return static_cast<int32_t>(kinoko::graphics::error_failure);
    const ScriptStorageView record(script);
    if (!record.get(&ScriptStorageRecord::loaded)) return 0;
    bool ok = false;
    if (record.get(&ScriptStorageRecord::compiled)) {
        ok = kinoko_execute_embedded_act_script(vm, script, environment) != 0;
    } else {
        const char* path = kinoko_string_data(record.bytes(&ScriptStorageRecord::file_name));
        ok = path && *path ? kinoko_compile_act_file(vm, path, environment) != 0
                          : kinoko_execute_act_source_script(vm, script, environment) != 0;
    }
    if (!ok) return static_cast<int32_t>(kinoko::graphics::error_failure);
    refresh_act_script_callbacks(vm, script, environment);
    act_script_owners.emplace(pair_data(environment), script);
    return 0;
}

int32_t kinoko_prepare_cact_layer_objects(SQVM* vm, KinokoActLayer* layer, int32_t* script_pair) {
    using namespace kinoko::act;
    if (!vm || !layer || !script_pair) return 0;
    const LayerStorageView storage(layer);
    auto reset = [vm](LayerObjectView object, const void* methods) {
        auto* old_vm = object.get(&LayerObjectRecord::vm);
        auto* pair = reinterpret_cast<int32_t*>(object.bytes(&LayerObjectRecord::value));
        if (object.get(&LayerObjectRecord::owns_reference) && old_vm)
            kinoko_sqrat_release_pair(old_vm, pair);
        object.set(&LayerObjectRecord::methods, methods);
        object.set(&LayerObjectRecord::vm, vm);
        object.set(&LayerObjectRecord::owns_reference, uint8_t{1});
        kinoko::script::pair::reset(pair);
    };
    const auto script = storage.view(&LayerStorageRecord::script_object);
    reset(script, kinoko_act_host_symbols()->layer_ref_vtable);
    ScriptValueStorage table{static_cast<int32_t>(OT_NULL)};
    if (!kinoko_sqrat_new_table(vm, table.data())) return 0;
    // The layer takes the table's external reference. The output only borrows it.
    script.set(&LayerObjectRecord::value, table);
    copy_pair(script_pair, table);
    if (!kinoko_publish_act_script_constants(vm, script_pair)) return 0;
    reset(storage.view(&LayerStorageRecord::layout_object), kinoko_act_host_symbols()->layer_layout_vtable);
    return 1;
}

// 41F580: publish in the ACT table, create a fresh script table, execute its
// script, then expose the inner native layer and associated resource wrappers.
// The second stack argument is unused by the original implementation.
extern "C" int32_t __fastcall kinoko_method_register_act_layer(KinokoActLayer* layer, void*, void* parent, int32_t) {
    using namespace kinoko::act;
    if (!layer || !parent) return kinoko::graphics::error_failure;
    const LayerObjectView parent_object(parent);
    const auto parent_pair = parent_object.get(&LayerObjectRecord::value);
    auto* vm = parent_object.get(&LayerObjectRecord::vm);
    if (!vm || parent_pair[0] == OT_NULL) return kinoko::graphics::error_failure;

    const LayerStorageView record(layer);
    std::memcpy(record.bytes(&LayerStorageRecord::origin_bits), record.bytes(&LayerStorageRecord::position),
                sizeof(LayerStorageRecord::origin_bits));
    ScriptRoot root(vm);
    if (!root) return kinoko::graphics::error_failure;
    LocalScriptObject klass(vm), outer(vm), inner(vm);
    ScriptValueStorage script{static_cast<int32_t>(OT_NULL)};
    if (!kinoko_publish_cact_layer_class(vm, root.get()) ||
        !get_pair(root.get(), "CActLayer", klass.data()) ||
        !kinoko_create_bound_instance(vm, parent_pair.data(), kinoko_string_data(record.bytes(&LayerStorageRecord::name)),
                                      klass.data(), layer, outer.data()) ||
        !kinoko_prepare_cact_layer_objects(vm, layer, script.data()))
        return kinoko::graphics::error_failure;

    const auto wrapper = record.view(&LayerStorageRecord::layout_object);
    kinoko_sqrat_assign_pair(vm, reinterpret_cast<int32_t*>(wrapper.bytes(&LayerObjectRecord::value)), outer.data());
    if (!kinoko_sqrat_raw_set_pair(vm, outer.data(), "script", script.data()) ||
        !kinoko_sqrat_set_pair(vm, script.data(), "thisAct", parent_pair.data()) ||
        kinoko_register_act_script(record.bytes(&LayerStorageRecord::script),
                                   record.bytes(&LayerStorageRecord::script_object)) < 0)
        return kinoko::graphics::error_failure;

    // Resource binding still runs when creation of the inner wrapper fails.
    const bool bound = kinoko_create_bound_instance(vm, script.data(), "layer", klass.data(), layer, inner.data()) != 0;
    if (auto* resource = record.view(&LayerStorageRecord::association).get(&LayerAssociationRecord::resource)) {
        const ResourceMethods methods(resource);
        methods.bind_table(record.bytes(&LayerStorageRecord::layout_object), "resource");
        methods.bind_object(record.bytes(&LayerStorageRecord::script_object), "resource");
    }
    return bound ? kinoko::graphics::ok : kinoko::graphics::error_failure;
}

namespace {
template<class Publish>
int32_t bind_layout_objects(KinokoActLayer* layer, void* layout, Publish publish) {
    using namespace kinoko::act;
    if (!layer) return kinoko::graphics::error_failure;
    const LayerStorageView record(layer);
    const auto wrapper = record.view(&LayerStorageRecord::layout_object);
    const auto receiver = wrapper.get(&LayerObjectRecord::value);
    if (receiver[0] == OT_NULL) return kinoko::graphics::error_failure;
    auto* vm = wrapper.get(&LayerObjectRecord::vm);
    if (!vm) return kinoko::graphics::error_argument;

    ScriptRoot root(vm);
    if (!root) return kinoko::graphics::error_failure;
    LocalScriptObject klass(vm), outer(vm), script(vm);
    if (!publish(vm, root.get(), klass.data()) ||
        !kinoko_create_unbound_instance(vm, klass.data(), layout, outer.data()) ||
        !kinoko_sqrat_raw_set_pair(vm, receiver.data(), "layout", outer.data()))
        return kinoko::graphics::error_failure;

    const auto environment = record.view(&LayerStorageRecord::script_object).get(&LayerObjectRecord::value);
    return kinoko_create_bound_instance(vm, environment.data(), "layout", klass.data(), layout, script.data())
        ? kinoko::graphics::ok : kinoko::graphics::error_failure;
}
}

int32_t kinoko_bind_original_layout(KinokoActLayout* layout, bool map) {
    using namespace kinoko::act;
    if (!layout) return kinoko::graphics::error_failure;
    auto* layer = map ? kinoko::map::LayoutView(layout).get(&kinoko::map::LayoutRecord::owning_layer)
                      : kinoko::native::RecordView<Layout2DRecord>(layout).get(&Layout2DRecord::layer);
    const auto result = bind_layout_objects(layer, layout, [map](SQVM* vm, void* root, int32_t* klass) {
        return map ? kinoko_publish_c2dmaplayout_class(vm, root, klass) != 0
                   : kinoko_publish_c2dlayout_class(vm, root) && get_pair(root, "C2DLayout", klass);
    });
    if (result != kinoko::graphics::ok) return result;
    const auto aliases = LayerStorageView(layer).view(&LayerStorageRecord::association)
        .view(&LayerAssociationRecord::property_aliases);
    if (map) {
        const kinoko::map::LayoutView view(layout);
        aliases.set(&LayerPropertyAliases::alpha, reinterpret_cast<float*>(view.bytes(&kinoko::map::LayoutRecord::alpha)));
        aliases.set(&LayerPropertyAliases::blend, reinterpret_cast<int32_t*>(view.bytes(&kinoko::map::LayoutRecord::blend)));
    } else {
        const kinoko::native::RecordView<Layout2DRecord> view(layout);
        const auto rotation = view.view(&Layout2DRecord::rotation);
        const auto pivot = view.view(&Layout2DRecord::rotation_pivot);
        const auto scale = view.view(&Layout2DRecord::scale);
        const auto scale_pivot = view.view(&Layout2DRecord::scale_pivot);
        const LayerPropertyAliases values{
            reinterpret_cast<float*>(rotation.bytes(&Position3::x)), reinterpret_cast<float*>(rotation.bytes(&Position3::y)), reinterpret_cast<float*>(rotation.bytes(&Position3::z)),
            reinterpret_cast<float*>(pivot.bytes(&Position3::x)), reinterpret_cast<float*>(pivot.bytes(&Position3::y)), reinterpret_cast<float*>(pivot.bytes(&Position3::z)),
            reinterpret_cast<float*>(scale.bytes(&Position3::x)), reinterpret_cast<float*>(scale.bytes(&Position3::y)), reinterpret_cast<float*>(scale.bytes(&Position3::z)),
            reinterpret_cast<float*>(scale_pivot.bytes(&Position3::x)), reinterpret_cast<float*>(scale_pivot.bytes(&Position3::y)), reinterpret_cast<float*>(scale_pivot.bytes(&Position3::z)),
            reinterpret_cast<float*>(view.bytes(&Layout2DRecord::alpha)), reinterpret_cast<int32_t*>(view.bytes(&Layout2DRecord::blend)),
            reinterpret_cast<int32_t*>(view.bytes(&Layout2DRecord::red)), reinterpret_cast<int32_t*>(view.bytes(&Layout2DRecord::green)), reinterpret_cast<int32_t*>(view.bytes(&Layout2DRecord::blue))};
        kinoko::memory::store(aliases.data(), values);
    }
    return 0;
}

extern "C" int32_t __fastcall kinoko_method_register_layout(KinokoActLayout* layout, void *) {
    return kinoko_bind_original_layout(layout, false);
}
extern "C" int32_t __fastcall kinoko_method_register_map_layout(KinokoActLayout* layout, void *) {
    return kinoko_bind_original_layout(layout, true);
}

namespace {
template<class T> T* native_instance_argument(SQVM* vm, int32_t* index = nullptr) {
    void* value = nullptr;
    if (SQ_FAILED(sq_getinstanceup(vm, 1, &value, nullptr)) || !value ||
        (index && SQ_FAILED(get_game_integer(vm, 2, index)))) return nullptr;
    return static_cast<T*>(value);
}
}

intptr_t kinoko_map_chip_count(SQVM* vm) {
    auto* layout = native_instance_argument<KinokoActLayout>(vm);
    if (!layout) return 0;
    sq_pushinteger(vm, kinoko::map::placement_count(layout));
    return 1;
}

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
    auto* placement = get_pair(root.get(), "ChipLayout", klass.data())
        ? kinoko::map::placement_at(layout, index) : nullptr;
    if (placement && kinoko_create_unbound_instance(vm, klass.data(), placement, instance.data()))
        sq_pushobject(vm, kinoko::script::pair::read(instance.data()));
    else
        sq_pushnull(vm);
    return 1;
}

intptr_t kinoko_map_get_chip_by_position(SQVM* vm) {
    int32_t x = 0, y = 0;
    auto* layout = native_instance_argument<KinokoActLayout>(vm, &x);
    // GetChipByPosition calls 435220, whose 435243..435265 prologue binds
    // an empty cache even for invisible event layers. Other chip-data users
    // (e.g. PreArrangement) do not have this lazy-binding contract.
    const bool valid_position = layout &&
        get_game_integer(vm, 3, &y) >= 0;
    struct kinoko_mcd_data *data = valid_position
        ? kinoko_map_query_chip_data(layout) : nullptr;
    int32_t found = -1;
    if (valid_position && data != nullptr) {
        auto* layer = kinoko::map::LayoutView(layout).get(&kinoko::map::LayoutRecord::owning_layer);
        for (int32_t index = 0;; ++index) {
            auto* record = kinoko::map::placement_at(layout, index);
            if (!record) break;
            struct kinoko_mcd_chip *chip = kinoko_mcd_find_chip(data, record->chip_id);
            int32_t left = record->left;
            int32_t top = record->top;
            record->fractional_left = (float)left +
                (layer ? kinoko::map::LayerView(layer).get(&kinoko::map::LayerRecord::position_x) : 0.0f);
            record->fractional_top = (float)top +
                (layer ? kinoko::map::LayerView(layer).get(&kinoko::map::LayerRecord::position_y) : 0.0f);
            if (chip != nullptr && left <= x && top <= y &&
                (int64_t)left + kinoko_mcd_i16(chip->bytes + 12) > x &&
                (int64_t)top + kinoko_mcd_i16(chip->bytes + 14) > y) {
                found = index;
                break;
            }
        }
    }
    sq_pushinteger(vm, found);
    return 1;
}

intptr_t kinoko_map_set_chip_rect(SQVM* vm) {
    int32_t id = 0, rectangle[4];
    auto* layout = native_instance_argument<KinokoActLayout>(vm, &id);
    for (int32_t i=0;i<4;++i) {
        if (get_game_integer(vm, i+3, rectangle+i)<0) {
            sq_pushbool(vm,SQFalse);return 1;
        }
    }
    const bool ok=kinoko::map::set_chip_rectangle(layout,id,
        static_cast<int16_t>(rectangle[0]),static_cast<int16_t>(rectangle[1]),
        static_cast<int16_t>(rectangle[2]),static_cast<int16_t>(rectangle[3]));
    sq_pushbool(vm,ok ? SQTrue : SQFalse);
    return 1;
}

intptr_t kinoko_map_set_chip_layout(SQVM* vm) {
    int32_t index = -1, left = 0, top = 0;
    auto* layout = native_instance_argument<KinokoActLayout>(vm, &index);
    auto* record = kinoko::map::placement_at(layout, index);
    int32_t ok = record != 0 && get_game_integer(vm, 3, &left) >= 0 &&
                 get_game_integer(vm, 4, &top) >= 0;
    if (ok) {
        record->left = left;
        record->top = top;
    }
    sq_pushbool(vm, ((ok) != 0));
    return 1;
}

intptr_t kinoko_map_set_chip_id(SQVM* vm) {
    int32_t index = -1, id = 0;
    auto* layout = native_instance_argument<KinokoActLayout>(vm, &index);
    auto* record = kinoko::map::placement_at(layout, index);
    int32_t ok = record != 0 && get_game_integer(vm, 3, &id) >= 0;
    if (ok)
        record->chip_id = static_cast<uint32_t>(id);
    sq_pushbool(vm, ((ok) != 0));
    return 1;
}

intptr_t kinoko_map_get_chip_id(SQVM* vm) {
    int32_t index = -1;
    auto* layout = native_instance_argument<KinokoActLayout>(vm, &index);
    auto* record = kinoko::map::placement_at(layout, index);
    sq_pushinteger(vm, record ? static_cast<int32_t>(record->chip_id) : -1);
    return 1;
}

intptr_t kinoko_map_prearrangement(SQVM* vm) {
    auto* layout = native_instance_argument<KinokoActLayout>(vm, nullptr);
    struct kinoko_mcd_data *data = kinoko_map_cached_chip_data(layout);
    if (layout == 0 || data == nullptr) {
        sq_pushinteger(vm, (int32_t)kinoko::graphics::error_failure);
        return 1;
    }
    kinoko::map::prepare_placements(layout);
    sq_pushinteger(vm, 0);
    return 1;
}

// Original 433740 stores the fractional position and truncates it into left.
// 433770 intentionally updates only f_top; preserve that asymmetry.
intptr_t kinoko_chip_set_fractional_left(SQVM* vm) {
    auto* chip = native_instance_argument<kinoko::map::Placement>(vm);
    SQFloat value = 0;
    if (!chip || !kinoko::script::upstream::sqrat_float_argument(vm, 2, value)) return 0;
    chip->fractional_left = value;
    // __ftol2_sse produces a signed 64-bit integer; the caller keeps EAX.
    const int64_t truncated = std::isfinite(value) &&
        static_cast<double>(value) >= -9223372036854775808.0 &&
        static_cast<double>(value) < 9223372036854775808.0
        ? static_cast<int64_t>(value) : INT64_MIN;
    chip->left = static_cast<int32_t>(truncated);
    return 0;
}

intptr_t kinoko_map_get_left(SQVM* vm) {
    auto* layout = native_instance_argument<KinokoActLayout>(vm, nullptr);
    auto* first = kinoko::map::placement_at(layout, 0);
    sq_pushinteger(vm, first ? first->left : 0);
    return 1;
}

// Original 435F00 scans backwards only within maxChipWidth of the last left.
intptr_t kinoko_map_get_right(SQVM* vm) {
    using namespace kinoko::map;
    auto* layout = native_instance_argument<KinokoActLayout>(vm);
    const auto range = layout ? LayoutView(layout).get(&LayoutRecord::placements) : PlacementBuffer{};
    int32_t right = range.end != range.begin ? range.end[-1].left : 0;
    auto* data = kinoko_map_cached_chip_data(layout);
    if (range.end != range.begin && data) {
        const auto minimum = static_cast<int32_t>(static_cast<uint32_t>(right) -
            static_cast<uint32_t>(LayoutView(layout).get(&LayoutRecord::max_chip_width)));
        for (auto* record = range.end; record != range.begin;) {
            --record;
            const auto left = record->left;
            if (left < minimum) break;
            auto* chip = kinoko_mcd_find_chip(data, record->chip_id);
            if (chip) {
                const auto edge = static_cast<int32_t>(static_cast<uint32_t>(left) + kinoko_mcd_i16(chip->bytes + 12));
                if (edge >= right) right = edge;
            }
        }
    }
    sq_pushinteger(vm, right);
    return 1;
}

namespace {
PropertyAccess view_property_access(int32_t kind) {
    switch (kind) {
    case 1: return {kinoko_c2dlayout_get_float, kinoko_c2dlayout_set_float};
    case 2: return {kinoko_cact_layer_get_bool, kinoko_cact_layer_set_bool};
    case 3: return {kinoko_native_view_get_short, kinoko_native_view_set_short};
    case 4: return {kinoko_cact_layer_get_string, kinoko_cact_layer_set_string};
    default: return {kinoko_c2dlayout_get_int, kinoko_c2dlayout_set_int};
    }
}

bool define_view_properties(SQVM* vm, const int32_t* klass,
    const kinoko_native_view_property* properties, int32_t count, ViewKind kind) {
    if (count < 0 || (count && !properties)) return false;
    LocalPropertyTables handles(vm);
    const auto& tables = handles.tables;
    if (!kinoko_sqrat_new_table(vm, tables.getters) || !kinoko_sqrat_new_table(vm, tables.setters) ||
        !initialize_native_property_class(vm, klass, tables))
        return false;
    for (int32_t i = 0; i < count; ++i) {
        const auto& property = properties[i];
        if (!tables.add(vm, {property.name, property.offset, view_property_access(property.kind)}))
            return false;
    }
    const auto bind = [vm](const int32_t* target, const char* name, SQFUNCTION callback) {
        return kinoko_sqrat_set_native_closure(vm, target, name, callback, nullptr, 0) != 0;
    };
    if (kind == ViewKind::chip_layout)
        return bind(tables.setters, "f_left", kinoko_chip_set_fractional_left);
    if (kind != ViewKind::map_layout) return true;
    return bind(tables.getters, "left", kinoko_map_get_left) &&
        bind(tables.getters, "right", kinoko_map_get_right) &&
        bind(klass, "PreArrangement", kinoko_map_prearrangement) &&
        bind(tables.getters, "chipCount", kinoko_map_chip_count) &&
        bind(klass, "GetChipLayout", kinoko_map_get_chip_layout) &&
        bind(klass, "GetChipByPosition", kinoko_map_get_chip_by_position) &&
        bind(klass, "SetChipRect", kinoko_map_set_chip_rect) &&
        bind(klass, "SetChipLayout", kinoko_map_set_chip_layout) &&
        bind(klass, "SetChipID", kinoko_map_set_chip_id) &&
        bind(klass, "GetChipID", kinoko_map_get_chip_id);
}
}

int32_t kinoko_publish_map_view_class(SQVM* vm, void* root, const char* name,
    const kinoko_native_view_property* properties, int32_t property_count, int32_t is_map, int32_t* out) {
    return kinoko::act::publish_root_class(vm, root, name, out, [=](const int32_t* klass) {
        const auto kind = is_map ? ViewKind::map_layout :
            (std::strcmp(name, "ChipLayout") == 0 ? ViewKind::chip_layout : ViewKind::ordinary);
        return define_view_properties(vm, klass, properties, property_count, kind);
    });
}

int32_t kinoko_publish_c2dmaplayout_class(SQVM* vm, void* root,
                                                int32_t out[sizeof(HSQOBJECT)/sizeof(int32_t)]) {
    static const struct kinoko_native_view_property map_properties[] = {
        { "layerType", offsetof(kinoko::map::LayoutRecord,layer_type), 0 }, { "maxChipWidth", offsetof(kinoko::map::LayoutRecord,max_chip_width), 0 },
        { "maxChipHeight", offsetof(kinoko::map::LayoutRecord,max_chip_height), 0 }, { "mapChipLeft", offsetof(kinoko::map::LayoutRecord,chip_left), 0 },
        { "mapChipRight", offsetof(kinoko::map::LayoutRecord,chip_right), 0 }, { "mapChipTop", offsetof(kinoko::map::LayoutRecord,chip_top), 0 },
        { "mapChipBottom", offsetof(kinoko::map::LayoutRecord,chip_bottom), 0 }, { "alpha", offsetof(kinoko::map::LayoutRecord,alpha), 1 },
        { "scale", offsetof(kinoko::map::LayoutRecord,scale), 1 }, { "blend", offsetof(kinoko::map::LayoutRecord,blend), 0 }
    };
    using kinoko::map::Placement;
    static constexpr kinoko_native_view_property chip_properties[] = {
        {"chipID", offsetof(Placement, chip_id), 0},
        {"left", offsetof(Placement, left), 0},
        {"top", offsetof(Placement, top), 0},
        {"f_left", offsetof(Placement, fractional_left), 1},
        {"f_top", offsetof(Placement, fractional_top), 1},
        {"layoutID", offsetof(Placement, load_ordinal), 0},
        {"visible", offsetof(Placement, visible), 2},
        {"alpha", offsetof(Placement, alpha), 1}
    };
    int32_t chip_class[sizeof(HSQOBJECT)/sizeof(int32_t)] = { static_cast<int32_t>(OT_NULL), 0 };
    int32_t ok = kinoko_publish_map_view_class(vm, root, "ChipLayout", chip_properties, std::size(chip_properties), 0, chip_class);
    kinoko_sqrat_release_pair(vm, chip_class);
    return ok && kinoko_publish_map_view_class(vm, root, "C2DMapLayout", map_properties, std::size(map_properties), 1, out);
}

// 433C90: cdecl, one VM argument, kinoko::graphics::Result result (IDA 4341ED: retn).
extern "C" int32_t kinoko_register_map_layout_class(SQVM* machine) {
    return register_root_class(machine, [](SQVM* vm, void* root) {
        int32_t klass[sizeof(HSQOBJECT)/sizeof(int32_t)] = {static_cast<int32_t>(OT_NULL), 0};
        const auto ok = kinoko_publish_c2dmaplayout_class(vm, root, klass);
        kinoko_sqrat_release_pair(vm, klass);
        return ok;
    });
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
    if (root && get_pair(root.get(), "ChipInfo", klass.data()) && data && data->chips) {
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

intptr_t kinoko_resource_set_chip_flag(SQVM* vm) {
    auto* resource = native_instance_argument<KinokoActResource>(vm);
    SQInteger id = 0, flag = -1;
    // Original 42FEF8/42FEFD accepts only bit zero, despite the 64-bit storage.
    auto *data = resource ? kinoko::act::chip_resource(resource).data.get() : nullptr;
    auto *chip = data && kinoko::script::upstream::sqrat_integer_argument(vm, 2, id) &&
        kinoko::script::upstream::sqrat_integer_argument(vm, 3, flag) && flag == 0
        ? kinoko_mcd_find_chip(data, static_cast<uint32_t>(id)) : nullptr;
    if (chip) {
        const kinoko::map::ChipView view(chip->bytes);
        auto bits = view.get(&kinoko::map::ChipDefinition::flags);
        bits = kinoko::script::upstream::sqrat_bool_argument(vm, 4) ? bits | 1u : bits & ~1u;
        view.set(&kinoko::map::ChipDefinition::flags, bits);
    }
    sq_pushbool(vm, chip != nullptr);
    return 1;
}

int32_t kinoko_publish_chip_resource_class(SQVM* vm, void* root, int32_t* out) {
    using kinoko::map::ChipDefinition;
    using kinoko::act::ChipResource;
    static constexpr kinoko_native_view_property info_properties[] = {
        {"chipID", offsetof(ChipDefinition, chip_id), 0},
        {"textureID", offsetof(ChipDefinition, texture_id), 0},
        {"left", offsetof(ChipDefinition, source_left), 3},
        {"top", offsetof(ChipDefinition, source_top), 3},
        {"width", offsetof(ChipDefinition, width), 3},
        {"height", offsetof(ChipDefinition, height), 3},
        {"flag0", offsetof(ChipDefinition, flags), 0},
        {"flag1", offsetof(ChipDefinition, flags_high), 0},
        {"visible", offsetof(ChipDefinition, visible), 2},
        {"boundType", offsetof(ChipDefinition, shape), 3},
        {"boundLeft", offsetof(ChipDefinition, bound_left), 3},
        {"boundTop", offsetof(ChipDefinition, bound_top), 3},
        {"boundWidth", offsetof(ChipDefinition, bound_width), 3},
        {"boundHeight", offsetof(ChipDefinition, bound_height), 3}
    };
    static constexpr kinoko_native_view_property resource_properties[] = {
        {"resourceID", offsetof(ChipResource, id), 0},
        {"stName", offsetof(ChipResource, name), 4}
    };
    return kinoko::act::publish_root_class(vm, root, "CActResourceChip", out, [vm, root](const int32_t* klass) {
        kinoko::act::ScriptValueStorage info{static_cast<int32_t>(OT_NULL)};
        if (!kinoko_publish_map_view_class(vm, root, "ChipInfo", info_properties, std::size(info_properties), 0, info.data()))
            return false;
        kinoko_sqrat_release_pair(vm, info.data());
        return define_view_properties(vm, klass, resource_properties, std::size(resource_properties)) &&
            kinoko_sqrat_set_native_closure(vm, klass, "GetChipInfo", kinoko_resource_get_chip_info, nullptr, 0) &&
            kinoko_sqrat_set_native_closure(vm, klass, "SetChipFlag", kinoko_resource_set_chip_flag, nullptr, 0);
    });
}

// Reconstructed C callers use this cdecl port; the virtual slot has its own
// ECX/stack-cleanup adapter matching original 42F350 (retn 4).
extern "C" int32_t kinoko_register_chip_resource_class(SQVM* machine) {
    return register_root_class(machine, [](SQVM* vm, void* root) {
        int32_t klass[sizeof(HSQOBJECT)/sizeof(int32_t)] = {static_cast<int32_t>(OT_NULL), 0};
        const auto ok = kinoko_publish_chip_resource_class(vm, root, klass);
        kinoko_sqrat_release_pair(vm, klass);
        return ok;
    });
}


extern "C" int32_t __fastcall kinoko_method_register_chip_resource(
    void* receiver, void *, SQVM* vm) {
    return kinoko_register_chip_resource_class(vm);
}

int32_t kinoko_get_act_resource_class(SQVM* vm, KinokoActResource* resource, int32_t* out) {
    if (!vm || !resource || !out) return 0;
    const auto* methods = kinoko::memory::load<const void*>(resource);
    const bool mesh = methods == kinoko::mesh::resource_methods();
    if (!mesh && methods != kinoko_act_host_symbols()->chip_resource_vtable) {
        if (kinoko_resource2d_class_pair[0] != OT_CLASS || !pair_data(kinoko_resource2d_class_pair))
            return 0;
        copy_pair(out, kinoko_resource2d_class_pair);
        kinoko_sqrat_retain_pair(vm, out);
        return 1;
    }
    kinoko::act::ScriptRoot root(vm);
    if (!root) return 0;
    return mesh ? kinoko_publish_mesh_resource_class(vm, root.get(), out)
                : kinoko_publish_chip_resource_class(vm, root.get(), out);
}

// Resource Object/Table publication recovered from 4467E0/446920 and the
// corresponding Chip/RenderTarget entries. The Sqrat wrapper remains an ABI
// record; source ClassType::PushInstance owns the actual instance operation.
int32_t kinoko_bind_original_resource(KinokoActResource* resource, void* object,
                                      const char* name, const char* class_name, bool raw) {
    using namespace kinoko::act;
    if (!resource || !object) return kinoko::graphics::error_failure;
    const LayerObjectView wrapper(object);
    const auto receiver = wrapper.get(&LayerObjectRecord::value);
    auto* vm = wrapper.get(&LayerObjectRecord::vm);
    if (!vm || receiver[0] == OT_NULL) return kinoko::graphics::error_failure;
    if (!name || !*name) {
        if (raw) return kinoko::graphics::error_failure;
        name = kinoko_string_data(ResourcePublicationView(resource).bytes(&ResourcePublicationRecord::name));
    }

    ScriptRoot root(vm);
    if (!root) return kinoko::graphics::error_failure;
    LocalScriptObject klass(vm), instance(vm);
    const auto find_class = [&] {
        return get_pair(root.get(), class_name, klass.data()) && klass.object.value[0] == OT_CLASS;
    };
    if (!find_class()) {
        kinoko_sqrat_release_pair(vm, klass.data());
        if (ResourceMethods(resource).register_class(vm) < 0 || !find_class())
            return kinoko::graphics::error_failure;
    }
    const bool bound = raw
        ? kinoko_create_unbound_instance(vm, klass.data(), resource, instance.data()) &&
          kinoko_sqrat_raw_set_pair(vm, receiver.data(), name, instance.data())
        : kinoko_create_bound_instance(vm, receiver.data(), name, klass.data(), resource, instance.data()) != 0;
    return bound ? kinoko::graphics::ok : kinoko::graphics::error_failure;
}

int32_t kinoko_publish_act_resource_pairs(SQVM* vm, const int32_t* layer_pair,
                                        const int32_t* script_pair, KinokoActResource* resource) {
    if (!vm || !layer_pair || !script_pair) return 0;
    if (!resource) {
        const kinoko::act::ScriptValueStorage empty{static_cast<int32_t>(OT_NULL)};
        return kinoko_sqrat_raw_set_pair(vm, layer_pair, "resource", empty.data()) &&
               kinoko_sqrat_raw_set_pair(vm, script_pair, "resource", empty.data());
    }
    LocalScriptObject klass(vm);
    if (!kinoko_get_act_resource_class(vm, resource, klass.data())) return 0;
    {
        // The outer layer uses newslot and drops its temporary before the raw script binding.
        LocalScriptObject outer(vm);
        if (!kinoko_create_bound_instance(vm, layer_pair, "resource", klass.data(), resource, outer.data()))
            return 0;
    }
    LocalScriptObject script(vm);
    return kinoko_create_unbound_instance(vm, klass.data(), resource, script.data()) &&
           kinoko_sqrat_raw_set_pair(vm, script_pair, "resource", script.data());
}

namespace {
// Own the three temporary Sqrat references across cloning and registration,
// as 450A56..450D61 does. Native ACTs/layers/resources remain borrowed here.
struct StageTables {
    SQVM *vm;
    kinoko::act::LayerObjectRecord act{}, global{}, resources{};
    explicit StageTables(SQVM* machine) : vm(machine) {
        for (auto *object : {&act, &global, &resources}) {
            object->methods = kinoko_act_host_symbols()->sq_object_vtable;
            object->vm = machine; object->value[0] = static_cast<int32_t>(OT_NULL);
        }
    }
    StageTables(const StageTables&) = delete;
    StageTables& operator=(const StageTables&) = delete;
    ~StageTables() {
        for (auto *object : {&resources, &global, &act})
            kinoko_sqrat_release_pair(vm, object->value.data());
    }
    bool resolve(KinokoActRuntime* resource, const char *document_name = nullptr) {
        const kinoko::native::RecordView<kinoko::act::RuntimeRecord> runtime(resource);
        kinoko::act::LayerObjectRecord root{act.methods,vm,runtime.get(&kinoko::act::RuntimeRecord::environment),0,{}};
        const auto *name = document_name ? document_name : kinoko_string_data(runtime.bytes(&kinoko::act::RuntimeRecord::name));
        return name && *name && get_pair(&root, name, act.value.data()) &&
            act.value[0] == static_cast<int32_t>(OT_TABLE) &&
            get_pair(&act, "global", global.value.data()) && global.value[0] == static_cast<int32_t>(OT_TABLE) &&
            get_pair(&act, "resource", resources.value.data()) && resources.value[0] == static_cast<int32_t>(OT_TABLE);
    }
};
int publish_stage_objects(KinokoActDocument* act, KinokoActRuntime* runtime, StageTables &tables, int32_t *active_count) {
    using namespace kinoko::act;
    const DocumentView document(act);
    if (active_count) *active_count = 0;
    // Each virtual owns its own registration work. Ignore HRESULTs and re-read
    // the ranges after callbacks, rather than imposing a factory/rollback path.
    for (int32_t index = 0;; ++index) {
        const auto range = document.get(&DocumentRecord::resources);
        if (index >= static_cast<intptr_t>(reinterpret_cast<uintptr_t>(range.end)-reinterpret_cast<uintptr_t>(range.begin))/static_cast<intptr_t>(sizeof(*range.begin))) break;
        auto *resource = kinoko::memory::load<KinokoActResource *>(range.begin + index);
        ResourceMethods(resource).bind_object(&tables.resources, nullptr);
    }
    for (int32_t index = 0;; ++index) {
        const auto range = document.get(&DocumentRecord::layers);
        if (index >= static_cast<intptr_t>(reinterpret_cast<uintptr_t>(range.end)-reinterpret_cast<uintptr_t>(range.begin))/static_cast<intptr_t>(sizeof(*range.begin))) break;
        auto *layer = kinoko::memory::load<KinokoActLayer *>(range.begin + index);
        const auto status = LayerMethods(layer).bind(&tables.act, &tables.global);
        kinoko_trace_i32("act:layer-script-result", status >= 0);
        const kinoko::native::RecordView<LayerKeys> keys(layer);
        auto *head = keys.get(&LayerKeys::key_head);
        auto *key = head && head->next != head && keys.get(&LayerKeys::key_count) &&
            !keys.get(&LayerKeys::extra_count) ? head->next->key : nullptr;
        auto *layout = key ? kinoko::memory::load<LayoutKey>(key).layout : nullptr;
        if (layout) {
            const auto result = LayoutMethods(layout).register_class();
            kinoko_trace_i32("act:layout-register-result", result);
        }
        kinoko_trace_i32("act:layer-published", index);
        if (active_count) ++*active_count;
    }
    return 1;
}
}
int32_t kinoko_publish_act_layers(SQVM* vm, KinokoActDocument* act, KinokoActRuntime* runtime, int32_t *active_count) {
    if (active_count) *active_count = 0;
    if (!vm || !act || !runtime) return 0;
    StageTables tables(vm);
    if (!tables.resolve(runtime, kinoko_act_document_name(act))) return 0;
    return publish_stage_objects(act, runtime, tables, active_count);
}

int32_t kinoko_bind_act_resource_object(KinokoActRuntime* resource_ptr)
{
    using namespace kinoko::act;
    kinoko_trace_i32("450950:bind-resource", kinoko::script::diagnostic_address(resource_ptr));
    if (!resource_ptr) return 0;
    const kinoko::native::RecordView<RuntimeRecord> runtime(resource_ptr);
    auto *holder = runtime.get(&RuntimeRecord::source_holder);
    auto *source = holder ? holder->document : nullptr;
    if (!source) return 0;
    auto* copy = kinoko::act::DocumentMethods(source).clone();
    if (!copy) return 0; // retained null-allocation boundary
    auto *previous = runtime.get(&RuntimeRecord::active_document);
    if (previous != copy) delete_document(previous);
    runtime.set(&RuntimeRecord::active_document, copy); // 450B4B, before holder allocation
    auto *new_holder = static_cast<KinokoActSourceHolder*>(std::malloc(sizeof(KinokoActSourceHolder)));
    if (new_holder) new_holder->document = runtime.get(&RuntimeRecord::active_document);
    auto *old_holder = runtime.get(&RuntimeRecord::active_holder);
    if (old_holder != new_holder) std::free(old_holder);
    runtime.set(&RuntimeRecord::active_holder, new_holder);
    kinoko_trace_i32("450950:bind-new-link", kinoko::script::diagnostic_address(new_holder));
    kinoko_trace("450950:bind-link-stored");
    if (!new_holder) return 0; // new document remains runtime-owned on allocation failure
    const DocumentView document(runtime.get(&RuntimeRecord::active_document));
    // Original 44FF90: these are borrowed aliases into the owned clone.
    const StagePropertyAliases aliases{
        reinterpret_cast<int32_t*>(document.bytes(&DocumentRecord::margin_left)),
        reinterpret_cast<int32_t*>(document.bytes(&DocumentRecord::margin_right)),
        reinterpret_cast<int32_t*>(document.bytes(&DocumentRecord::margin_top)),
        reinterpret_cast<int32_t*>(document.bytes(&DocumentRecord::margin_bottom)),
        reinterpret_cast<float*>(document.bytes(&DocumentRecord::offset_x)),
        reinterpret_cast<float*>(document.bytes(&DocumentRecord::offset_y)),
        document.bytes(&DocumentRecord::visible),
        reinterpret_cast<int32_t*>(document.bytes(&DocumentRecord::resolution_ms)),
        reinterpret_cast<int32_t*>(document.bytes(&DocumentRecord::screen_width)),
        reinterpret_cast<int32_t*>(document.bytes(&DocumentRecord::screen_height)),
        reinterpret_cast<kinoko::legacy::StringRecord*>(document.bytes(&DocumentRecord::name))};
    runtime.set(&RuntimeRecord::stage_properties, aliases);
    kinoko_trace("450950:bind-fields-stored");
    return 1;
}

int32_t kinoko_register_runtime_act_script(SQVM* vm, KinokoActRuntime* resource, KinokoActDocument* act) {
    using namespace kinoko::act;
    if (!vm || !resource || !act) return 0;
    const DocumentView document(act);
    const auto* name = kinoko_string_data(document.bytes(&DocumentRecord::name));
    const kinoko::native::RecordView<RuntimeRecord> runtime(resource);
    LayerObjectRecord root{nullptr, vm, runtime.get(&RuntimeRecord::environment), 0, {}};
    LocalScriptObject parent(vm), global(vm);
    if (!get_pair(&root, name, parent.data()) || !get_pair(&parent.object, "global", global.data()))
        return 0;
    return kinoko_register_act_script(document.bytes(&DocumentRecord::script), &global.object) >= 0;
}

int32_t kinoko_begin_stage_this(KinokoActRuntime* resource_ptr, int32_t stage) {
    using namespace kinoko::act;
    SQVM* vm = nullptr;
    int32_t result = static_cast<int32_t>(kinoko::graphics::error_failure);
    kinoko_trace_i32("450950:enter-resource", kinoko::script::diagnostic_address(resource_ptr));
    kinoko_trace_i32("450950:enter-stage", stage);
    if (!resource_ptr) return result;
    const kinoko::native::RecordView<RuntimeRecord> runtime(resource_ptr);
    {
        kinoko::runtime::Lock lock(runtime.get(&RuntimeRecord::lock));
        auto* holder = runtime.get(&RuntimeRecord::source_holder);
        if (holder && holder->document) {
            auto* source = holder->document;
            kinoko::act::DocumentMethods(source).resume_resources();
        }
        vm = runtime.get(&RuntimeRecord::vm);
        StageTables tables(vm);
        if (runtime.get(&RuntimeRecord::stage_active) != 1 && vm &&
            runtime.get(&RuntimeRecord::environment)[0] != static_cast<int32_t>(OT_NULL) && tables.resolve(resource_ptr)) {
            if (stage >= 0) runtime.set(&RuntimeRecord::current_time, stage);
            if (kinoko_bind_act_resource_object(resource_ptr)) {
                runtime.set(&RuntimeRecord::stage_active, uint8_t{1});
                result = 0;
                auto* act = runtime.get(&RuntimeRecord::active_document);
                int32_t layer_count = 0;
                publish_stage_objects(act, resource_ptr, tables, &layer_count);
                kinoko_trace_i32("450950:layer-count", layer_count);
                kinoko_register_act_script(DocumentView(act).bytes(&DocumentRecord::script), &tables.global);
                auto* source = runtime.get(&RuntimeRecord::source_holder)->document;
                kinoko_execute_act_callback(DocumentView(source).bytes(&DocumentRecord::script), offsetof(ScriptStorageRecord,initialize), "act:callback-init");
                for (int32_t index = 0;; ++index) {
                    const DocumentView current(runtime.get(&RuntimeRecord::active_document));
                    const auto layers = current.get(&DocumentRecord::layers);
                    if (!ordered_layers(layers) || index >= layer_distance(layers)) break;
                    auto* layer = layer_at(layers, index);
                    auto* script = layer ? LayerStorageView(layer).bytes(&LayerStorageRecord::script) : nullptr;
                    kinoko_execute_act_callback(script, offsetof(ScriptStorageRecord,initialize), "act:layer-callback-init");
                }
            }
        }
    }
    auto* act = runtime.get(&RuntimeRecord::active_document);
    const char* act_name = act ? kinoko_string_data(DocumentView(act).bytes(&DocumentRecord::name)) : nullptr;
    kinoko::script::diagnostic_name("450950:act-name", act_name);
    kinoko_trace_i32("450950:user", kinoko::script::diagnostic_address(resource_ptr));
    kinoko_trace_i32("450950:resource", kinoko::script::diagnostic_address(resource_ptr));
    kinoko_trace_i32("450950:vm", kinoko::script::diagnostic_address(vm));
    kinoko_trace_i32("450950:result", result);
    if (result == 0) {
        kinoko_trace_i32("450950:act", kinoko::script::diagnostic_address(runtime.get(&RuntimeRecord::source_holder)));
        // Trace originally reads the active byte together with the following padding.
        kinoko_trace_i32("450950:active", kinoko::memory::load<int32_t>(runtime.bytes(&RuntimeRecord::stage_active)));
    }
    return result;
}

int32_t kinoko_root_table_register_resource(void* root_object, KinokoActRuntime* resource) {
    using namespace kinoko::act;
    if (!root_object || !resource) return 0;
    const LayerObjectView root(root_object);
    auto* vm = root.get(&LayerObjectRecord::vm);
    if (!vm) return 0;
    kinoko_trace_i32("450f30:root", kinoko::script::diagnostic_address(root_object));
    kinoko_trace_i32("450f30:resource", kinoko::script::diagnostic_address(resource));
    kinoko_trace_i32("450f30:vm", kinoko::script::diagnostic_address(vm));

    const auto root_value = root.get(&LayerObjectRecord::value);
    if (!kinoko_bind_act_resource_root(resource, vm, root_value.data())) {
        kinoko_trace("450f30:root-bind-failed");
        return 0;
    }
    if (!kinoko_publish_cact_resource2d_class(vm, root_object)) {
        kinoko_trace("450f30:resource2d-class-failed");
        return 0;
    }
    const kinoko::native::RecordView<RuntimeRecord> runtime(resource);
    const auto* holder = runtime.get(&RuntimeRecord::source_holder);
    if (!holder || !holder->document) return 0;
    const DocumentView document(holder->document);
    const auto* act_name = kinoko_string_data(document.bytes(&DocumentRecord::name));
    if (!act_name || !*act_name) return 0;
    // Keep the registration key for teardown.
    kinoko_string_assign_cstr(reinterpret_cast<int32_t*>(runtime.bytes(&RuntimeRecord::name)), act_name);
    kinoko::script::diagnostic_name("450f30:act-name", act_name);

    StageTables tables(vm);
    auto* act_pair = tables.act.value.data();
    auto* global_pair = tables.global.value.data();
    auto* resource_pair = tables.resources.value.data();
    if (!kinoko_publish_cact_layer_class(vm, root_object) ||
        !kinoko_publish_acting_player_class(vm, root_object) ||
        !kinoko_sqrat_new_table(vm, act_pair) ||
        !kinoko_sqrat_set_pair(vm, root_value.data(), act_name, act_pair) ||
        !kinoko_sqrat_new_table(vm, global_pair) ||
        !kinoko_sqrat_new_table(vm, resource_pair))
        return 0;

    if (std::strcmp(act_name, "Fader2") == 0 &&
        global_pair[0] == OT_TABLE && pair_data(global_pair) != 0 &&
        !kinoko_is_release_watch_data(pair_data(global_pair)) &&
        kinoko_release_watch_count < 8) {
        kinoko_release_watch_data[kinoko_release_watch_count++] =
            pair_data(global_pair);
        kinoko::script::diagnostic_name("sq-watch:fader-global-name", act_name);
        kinoko_trace_i32("sq-watch:fader-global-data", pair_data(global_pair));
        kinoko_trace_i32("sq-watch:fader-global-internal",
                         static_cast<int32_t>(_table(kinoko::script::pair::read(global_pair))->_uiRef));
        kinoko_trace_ref_watch("fader-global-created",
                               kinoko_primary_shared_state,
                               global_pair[0], pair_data(global_pair));
    }

    kinoko_sqrat_bind_string(vm, act_pair, "stName", act_name);
    kinoko_sqrat_bind_int(vm, act_pair, "resolutionMs", document.get(&DocumentRecord::resolution_ms));
    kinoko_sqrat_bind_int(vm, act_pair, "screenWidth", document.get(&DocumentRecord::screen_width));
    kinoko_sqrat_bind_int(vm, act_pair, "screenHeight", document.get(&DocumentRecord::screen_height));
    if (!kinoko_sqrat_set_pair(vm, act_pair, "global", global_pair) ||
        !kinoko_sqrat_set_pair(vm, act_pair, "resource", resource_pair) ||
        !kinoko_sqrat_set_pair(vm, global_pair, "thisAct", act_pair) ||
        !kinoko_sqrat_set_delegate(vm, global_pair, act_pair) ||
        !kinoko_publish_act_script_constants(vm, global_pair))
        return 0;

    for (const char* alias : {"pl", "player"}) {
        LocalScriptObject player(vm);
        if (!kinoko_publish_acting_player(vm, act_pair, alias, resource, player.data())) return 0;
    }

    auto* script = document.bytes(&DocumentRecord::script);
    const auto* path = kinoko_string_data(ScriptStorageView(script).bytes(&ScriptStorageRecord::file_name));
    if (path && *path) kinoko::script::diagnostic_name("450f30:script-path", path);
    // Registration status is diagnostic. Invoke any captured OnCreate before
    // returning, leaving BeginStage to the script that selects this resource.
    tables.global.owns_reference = 1;
    const auto registered = kinoko_register_act_script(script, &tables.global);
    kinoko_trace_i32("450f30:embedded-script-result", registered >= 0);
    kinoko_execute_act_callback(script, offsetof(ScriptStorageRecord, on_create), "act:callback-oncreate");
    kinoko_trace("act:published-without-begin-stage");
    return 1;
}

int32_t kinoko_root_table_construct_this(KinokoActRuntime* runtime, SQVM* vm, void* existing) {
    using namespace kinoko::act;
    if (!runtime || !vm) return kinoko::graphics::error_argument;
    ScriptRoot root(vm);
    if (!root) return kinoko::graphics::error_failure;
    // The optional object only verifies VM identity.
    if (existing && LayerObjectView(existing).get(&LayerObjectRecord::vm) != vm)
        return kinoko::graphics::error_argument;
    return kinoko_root_table_register_resource(root.get(), runtime);
}

extern "C" int32_t __fastcall kinoko_method_bind_chip_object(KinokoActResource* resource, void *, void* object, const char *name) {
    return kinoko_bind_original_resource(resource, object, name, "CActResourceChip", false);
}

extern "C" int32_t __fastcall kinoko_method_bind_chip_table(KinokoActResource* resource, void *, void* object, const char *name) {
    return kinoko_bind_original_resource(resource, object, name, "CActResourceChip", true);
}

extern "C" int32_t __fastcall kinoko_method_bind_texture_object(KinokoActResource* resource, void *, void* object, const char *name) {
    return kinoko_bind_original_resource(resource, object, name, "CActResource2D", false);
}

extern "C" int32_t __fastcall kinoko_method_bind_texture_table(KinokoActResource* resource, void *, void* object, const char *name) {
    return kinoko_bind_original_resource(resource, object, name, "CActResource2D", true);
}

extern "C" int32_t __fastcall kinoko_method_bind_render_target_object(KinokoActResource* resource, void *, void* object, const char *name) {
    return kinoko_bind_original_resource(resource, object, name, "CActRenderTarget", false);
}

extern "C" int32_t __fastcall kinoko_method_bind_render_target_table(KinokoActResource* resource, void *, void* object, const char *name) {
    return kinoko_bind_original_resource(resource, object, name, "CActRenderTarget", true);
}

// Recovered 445530/455330 method bridges. Source Squirrel owns captures and
// values; preserve the existing trace calls and explicit x86 member dispatch.
extern "C" intptr_t kinoko_sqrat_call_integer0(struct SQVM* a1) {
    void* method_holder = nullptr;
    void* instance = nullptr;
    void* method;
    int32_t result;

    if (sq_getuserdata(a1, -1, (SQUserPointer*)(&method_holder), (SQUserPointer*)nullptr) < 0 ||
        method_holder == 0 || kinoko::memory::load<void*>(method_holder) == 0 ||
        sq_getinstanceup(a1, 1, (SQUserPointer*)(&instance), nullptr) < 0)
        return 0;
    method = kinoko::memory::load<void*>(method_holder);
    result = kinoko::method::invoke<int32_t>(
        (void *)(intptr_t)instance, (void *)(intptr_t)method);
    sq_pushinteger(a1, result);
    return 1;
}

extern "C" intptr_t kinoko_sqrat_call_integer1(struct SQVM* a1) {
    static std::atomic<int32_t> trace_count;
    void* outer_payload = nullptr;
    void* instance_ptr = nullptr;
    int32_t argument = 0;
    int32_t outer_status;
    int32_t instance_status;
    int32_t argument_status;
    int32_t result;
    void* method;
    int32_t trace_index;

    /* Original 455330 is a Sqrat native wrapper.  The first outer value is
       the userdata payload containing the target method; the first script
       argument is the class instance and the second is the integer argument.
       RetDec dropped the indirect __thiscall and returned the conversion
       status from 48A7D0 instead. */
    trace_index = ++trace_count;
    if (trace_index <= 128)
        kinoko_trace_i32("450950:wrapper-entry", kinoko::script::diagnostic_address(a1));
    outer_status = sq_getuserdata(a1, -1, (SQUserPointer*)(&outer_payload), (SQUserPointer*)nullptr);
    if (trace_index <= 128) {
        kinoko_trace_i32("450950:wrapper-top", sq_gettop(a1));
        kinoko_trace_i32("450950:wrapper-outer-status", outer_status);
        kinoko_trace_i32("450950:wrapper-outer", kinoko::script::diagnostic_address(outer_payload));
    }
    if (outer_payload == 0 || kinoko::memory::load<void*>(outer_payload) == 0)
        return 0;
    method = kinoko::memory::load<void*>(outer_payload);
    instance_status = sq_getinstanceup(a1, 1, (SQUserPointer*)(&instance_ptr), nullptr);
    argument_status = get_game_integer(a1, 2, &argument);
    if (argument_status < 0)
        return 0;
    if (trace_index <= 128) {
        kinoko_trace_i32("450950:wrapper-method", kinoko::script::diagnostic_address(method));
        kinoko_trace_i32("450950:wrapper-instance-status", instance_status);
        kinoko_trace_i32("450950:wrapper-instance", kinoko::script::diagnostic_address(instance_ptr));
        kinoko_trace_i32("450950:wrapper-argument-status", argument_status);
        kinoko_trace_i32("450950:wrapper-argument", argument);
        if (method == reinterpret_cast<void*>(kinoko_method_begin_stage))
            kinoko_trace("450950:wrapper-begin-stage");
    }
    result = kinoko::method::invoke<int32_t>(
        (void *)(intptr_t)instance_ptr,
        (void *)(intptr_t)method,
        argument);
    sq_pushinteger(a1, result);
    return 1;
}


namespace {
intptr_t string_property_set(SQVM* vm) {
    int32_t offset=0;
    auto* object=static_cast<unsigned char*>(kinoko_c2dlayout_property_offset(vm, &offset));
    if(!object) return 0;
    SQInteger value=0;
    if(!kinoko::script::upstream::sqrat_integer_argument(vm,2,value)) return 0;
    using Text=kinoko::text::StringLayout;
    if(offset==offsetof(Text,font_height)) value=std::clamp<SQInteger>(value,1,127);
    else if(offset==offsetof(Text,font_weight)) value=(std::max<SQInteger>)(value,1);
    else if(offset==offsetof(Text,red) || offset==offsetof(Text,green) || offset==offsetof(Text,blue) ||
        offset==offsetof(Text,base_red) || offset==offsetof(Text,base_green) || offset==offsetof(Text,base_blue)) value=std::clamp<SQInteger>(value,0,255);
    else if(offset==offsetof(Text,character_space) || offset==offsetof(Text,line_space)) value=(std::max<SQInteger>)(value,0);
    kinoko::memory::store(object+offset, static_cast<int32_t>(value));
    return 0;
}
intptr_t string_value_get(SQVM* vm) {
    int32_t offset=0;
    auto* object=static_cast<unsigned char*>(kinoko_c2dlayout_property_offset(vm, &offset));
    if(!object) return 0;
    sq_pushstring(vm,kinoko::legacy::StringView(object+offset).data(),-1);
    return 1;
}
intptr_t string_face_set(SQVM* vm) {
    int32_t offset=0;
    auto* object=static_cast<unsigned char*>(kinoko_c2dlayout_property_offset(vm, &offset));
    const SQChar* value=nullptr;
    if(!object || SQ_FAILED(sq_getstring(vm,2,&value))) return 0;
    static const char face[]="\x82\x6c\x82\x72\x20\x83\x53\x83\x56\x83\x62\x83\x4e";
    if(!*value) value=face;
    kinoko::legacy::StringView(object+offsetof(kinoko::text::StringLayout, face)).assign(value,static_cast<uint32_t>(std::strlen(value)));
    return 0;
}
template<int Method> intptr_t string_method(SQVM* vm) {
    const auto machine=vm;
    KinokoStringLayout* object=nullptr;
    if(SQ_FAILED(sq_getinstanceup(machine,1,reinterpret_cast<SQUserPointer*>(&object),nullptr)) || !object)
        return sq_throwerror(machine,"invalid CStringLayout receiver");
    if constexpr(Method==0 || Method==2 || Method==3 || Method==4 || Method==5)
        if(sq_gettop(machine)<2) return sq_throwerror(machine,"missing CStringLayout argument");
    try {
        int32_t result=0;
        if constexpr(Method==0 || Method==4) {
            const SQChar* text=nullptr;
            if(sq_gettype(machine,2)!=OT_NULL && SQ_FAILED(sq_getstring(machine,2,&text)))
                return sq_throwerror(machine,"expected text");
            if constexpr(Method==0) result=kinoko_string_push_back(object, text);
            else { sq_pushinteger(machine,kinoko_string_character_bytes(text));return 1; }
        } else if constexpr(Method==1) result=kinoko_string_clear(object);
        else if constexpr(Method==2 || Method==3) {
            SQInteger count=0;
            if(!kinoko::script::upstream::sqrat_integer_argument(machine,2,count)) return sq_throwerror(machine,"expected count");
            result=kinoko_string_pop(object, count, Method==2);
        } else if constexpr(Method==5) {
            KinokoStringLayout* source=nullptr;
            if(sq_gettype(machine,2)!=OT_NULL && SQ_FAILED(sq_getinstanceup(machine,2,reinterpret_cast<SQUserPointer*>(&source),nullptr)))
                return sq_throwerror(machine,"expected CStringLayout");
            result=kinoko_string_replicate(object, source);
        } else result=kinoko_string_mark_rebuild(object);
        sq_pushbool(machine,result!=0);return 1;
    } catch(...) { return sq_throwerror(machine,"CStringLayout allocation failed"); }
}
}

// 43EDA0 publishes a non-owning Sqrat class. Actual method/descriptor creation
// uses the vendored Sqrat bridge; no original code addresses or class registry.
extern "C" int32_t kinoko_publish_string_layout_class(SQVM* vm, void* root, int32_t* out) {
    using Text = kinoko::text::StringLayout;
    constexpr PropertyAccess number{kinoko_c2dlayout_get_float, kinoko_c2dlayout_set_float};
    constexpr PropertyAccess integer{kinoko_c2dlayout_get_int, string_property_set};
    constexpr PropertyAccess readonly{kinoko_c2dlayout_get_int, nullptr};
    static constexpr OffsetProperty properties[] = {
        {"alpha", offsetof(Text, alpha), number},
        {"blend", offsetof(Text, blend), integer},
        {"alignment", offsetof(Text, alignment), integer},
        {"scaleX", offsetof(Text, scale_x), number},
        {"scaleY", offsetof(Text, scale_y), number},
        {"wordBreakWidth", offsetof(Text, wrap_width), integer},
        {"stText", offsetof(Text, text), {string_value_get, kinoko_cact_layer_set_string}},
        {"stFontFaceName", offsetof(Text, face), {string_value_get, string_face_set}},
        {"fontHeight", offsetof(Text, font_height), integer},
        {"fontWeight", offsetof(Text, font_weight), integer},
        {"colorR", offsetof(Text, red), integer},
        {"colorG", offsetof(Text, green), integer},
        {"colorB", offsetof(Text, blue), integer},
        {"baseR", offsetof(Text, base_red), integer},
        {"baseG", offsetof(Text, base_green), integer},
        {"baseB", offsetof(Text, base_blue), integer},
        {"charactorSpace", offsetof(Text, character_space), integer},
        {"lineSpace", offsetof(Text, line_space), integer},
        {"addEdge", offsetof(Text, edge), {kinoko_cact_layer_get_bool, kinoko_cact_layer_set_bool}},
        {"cursorX", offsetof(Text, cursor_x), readonly},
        {"cursorY", offsetof(Text, cursor_y), readonly},
        {"queueCount", offsetof(Text, pending) + offsetof(kinoko::legacy::StringRecord, length), readonly}
    };
    struct Method { const char* name; intptr_t (*call)(SQVM*); };
    static constexpr Method methods[] = {
        {"PushBack", string_method<0>}, {"Clear", string_method<1>}, {"PopFront", string_method<2>},
        {"PopBack", string_method<3>}, {"GetCharacterBytes", string_method<4>},
        {"ReplicateText", string_method<5>}, {"Rebuild", string_method<6>}
    };

    return kinoko::act::publish_root_class(vm, root, "CStringLayout", out, [vm](const int32_t* klass) {
        LocalPropertyTables handles(vm);
        const auto& tables = handles.tables;
        if (!kinoko_sqrat_new_table(vm, tables.setters) || !kinoko_sqrat_new_table(vm, tables.getters) ||
            !initialize_native_property_class(vm, klass, tables) || !tables.add_all(vm, properties))
            return false;
        for (const auto& method : methods)
            if (!kinoko_sqrat_set_native_closure(vm, klass, method.name, method.call, nullptr, 0))
                return false;
        return true;
    });
}

extern "C" int32_t __fastcall kinoko_method_register_string_layout(KinokoStringLayout* layout, void*) {
    using namespace kinoko::act;
    auto* text = reinterpret_cast<kinoko::text::StringLayout*>(layout);
    auto* layer = text ? text->layer : nullptr;
    const auto result = bind_layout_objects(layer, layout, kinoko_publish_string_layout_class);
    if (result != kinoko::graphics::ok) return result;
    const auto aliases = LayerStorageView(layer).view(&LayerStorageRecord::association)
        .view(&LayerAssociationRecord::property_aliases);
    aliases.set(&LayerPropertyAliases::alpha, &text->alpha);
    aliases.set(&LayerPropertyAliases::blend, &text->blend);
    aliases.set(&LayerPropertyAliases::red, &text->red);
    aliases.set(&LayerPropertyAliases::green, &text->green);
    aliases.set(&LayerPropertyAliases::blue, &text->blue);
    return kinoko::graphics::ok;
}

namespace {
intptr_t mesh_replace_texture(SQVM* vm) {
    kinoko::mesh::Resource *resource=nullptr;
    KinokoActResource *texture=nullptr;
    const SQChar *name=nullptr;
    auto *machine=vm;
    if(SQ_FAILED(sq_getinstanceup(machine,1,reinterpret_cast<SQUserPointer*>(&resource),nullptr)) ||
        SQ_FAILED(sq_getstring(machine,2,&name)) ||
        SQ_FAILED(sq_getinstanceup(machine,3,reinterpret_cast<SQUserPointer*>(&texture),nullptr)) || !resource) return 0;
    sq_pushinteger(machine,kinoko::mesh::replace_texture(resource,name,texture));return 1;
}
}
extern "C" int32_t kinoko_publish_mesh_resource_class(SQVM* vm, void* root, int32_t* out) {
    using kinoko::mesh::Resource;
    static constexpr kinoko_native_view_property properties[] = {
        {"resourceID", offsetof(Resource, id), 0},
        {"stName", offsetof(Resource, name), 4},
        {"stMeshName", offsetof(Resource, mesh_name), 4}
    };
    return kinoko::act::publish_root_class(vm, root, "CActResourceMesh", out, [vm](const int32_t* klass) {
        return define_view_properties(vm, klass, properties, std::size(properties)) &&
            kinoko_sqrat_set_native_closure(vm, klass, "LoadMesh", kinoko_resource_load_texture, nullptr, 0) &&
            kinoko_sqrat_set_native_closure(vm, klass, "SetReplaceTexture", mesh_replace_texture, nullptr, 0);
    });
}
extern "C" int32_t __fastcall kinoko_method_register_mesh_resource(void*, void*, SQVM* vm) {
    return register_root_class(vm, [](SQVM* machine, void* root) {
        LocalScriptObject klass(machine);
        return kinoko_publish_mesh_resource_class(machine, root, klass.data());
    });
}
extern "C" int32_t __fastcall kinoko_method_bind_mesh_object(KinokoActResource* resource,void *,void* object,const char *name) {
    return kinoko_bind_original_resource(resource,object,name,"CActResourceMesh",false);
}
extern "C" int32_t __fastcall kinoko_method_bind_mesh_table(KinokoActResource* resource,void *,void* object,const char *name) {
    return kinoko_bind_original_resource(resource,object,name,"CActResourceMesh",true);
}
extern "C" int32_t __fastcall kinoko_method_register_layout_3d(KinokoActLayout* layout, void*) {
    using kinoko::act::Layout3DRecord;
    if (!layout) return kinoko::graphics::error_failure;
    auto* layer = kinoko::native::RecordView<Layout3DRecord>(layout).get(&Layout3DRecord::layer);
    // 43C2B0 spells the translation-Z script property "coS_z". Do not invent
    // a trans_z alias or copy the serialized trans/roll offset alias into SQ.
    static constexpr kinoko_native_view_property properties[] = {
        {"trans_x", offsetof(Layout3DRecord, translation.x), 1},
        {"trans_y", offsetof(Layout3DRecord, translation.y), 1},
        {"coS_z", offsetof(Layout3DRecord, translation.z), 1},
        {"roll_x", offsetof(Layout3DRecord, rotation.x), 1},
        {"roll_y", offsetof(Layout3DRecord, rotation.y), 1},
        {"roll_z", offsetof(Layout3DRecord, rotation.z), 1},
        {"scale_x", offsetof(Layout3DRecord, scale.x), 1},
        {"scale_y", offsetof(Layout3DRecord, scale.y), 1},
        {"scale_z", offsetof(Layout3DRecord, scale.z), 1}
    };
    return bind_layout_objects(layer, layout, [](SQVM* vm, void* root, int32_t* klass) {
        return kinoko_publish_map_view_class(vm, root, "C3DLayout", properties, std::size(properties), 0, klass);
    });
}
