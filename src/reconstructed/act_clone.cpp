#include "kinoko/act_method_dispatch.hpp"
#include "kinoko/act_resource_records_io.hpp"
#include "kinoko/act_clone.h"
#include "kinoko/memory_access.hpp"
#include "kinoko/act_layout_records.hpp"
#include "kinoko/texture_store.h"
#include "kinoko/act_runtime.h"
#include "kinoko/act_host.h"
#include "kinoko/legacy_abi.h"
#include "kinoko/legacy_string.hpp"
#include "kinoko/legacy_method_entries.h"
#include <memory>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <new>

namespace {
using namespace kinoko::act;

}

// Original 42B580/42B5C0/42B3F0. Keep both constructor vtables; the sprite
// assignment copies offsets 8..235, and layout assignment copies 236..312.
// Padding 313..315 is not part of the source assignment.
extern "C" KinokoActLayout* __fastcall kinoko_method_clone_c2d_layout(KinokoActLayout* source, void*) {
    if (!source) return nullptr;
    auto* result=static_cast<unsigned char*>(std::calloc(1,sizeof(Layout2DRecord)));
    if (!result) return nullptr;
    kinoko_construct_c2dlayout(reinterpret_cast<KinokoActLayout*>(result));
    constexpr auto begin=offsetof(Layout2DRecord,quad)+sizeof(void*);
    constexpr auto end=offsetof(Layout2DRecord,pivots_initialized)+sizeof(uint8_t);
    std::memcpy(result+begin,reinterpret_cast<const unsigned char*>(source)+begin,end-begin);
    return reinterpret_cast<KinokoActLayout*>(result);
}

namespace {
// 42F9D0/42FA50 and 446AF0/446B70/449B70 copy different resource fields.
// Cloned chip resources share decoded MCD ownership; names remain independent.
KinokoActResource* clone_resource(KinokoActResource* source, const void* vtable, bool chip) {
    if (!source) return 0;
    auto destroy=[](unsigned char* value) {
        if (value) kinoko_destroy_cact_resource(reinterpret_cast<KinokoActResource*>(value));
    };
    std::unique_ptr<unsigned char,decltype(destroy)> owned(
        chip ? reinterpret_cast<unsigned char*>(create_chip_resource(vtable))
             : reinterpret_cast<unsigned char*>(create_texture_resource(vtable)),destroy);
    if (!owned) return 0;
    auto* result=reinterpret_cast<KinokoActResource*>(owned.get());
    if (chip) {
        auto& output = chip_resource(result);
        const auto& input = chip_resource(source);
        output.id = input.id;
        if (!output.copy_names(input)) return 0;
        output.data = input.data;
    } else {
        auto& output = texture_resource(result);
        const auto& input = texture_resource(source);
        output.id = input.id;
        if (!output.copy_names(input)) return 0;
        output.borrows_texture = 1; // Both original clone methods mark borrowing.
        output.copy_image_properties(input);
        const auto handle = input.texture;
        if (handle) {
            if (!kinoko_texture_retain(handle)) return 0;
            output.retained_texture = handle;
        }
        output.texture = handle;
    }
    return reinterpret_cast<KinokoActResource*>(owned.release());
}
}
extern "C" KinokoActResource* __fastcall kinoko_method_clone_chip_resource(KinokoActResource* source, void*) {
    try { return clone_resource(source,kinoko_act_host_symbols()->chip_resource_vtable,true); }
    catch (...) { return 0; }
}
extern "C" KinokoActResource* __fastcall kinoko_method_clone_texture_resource(KinokoActResource* source, void*) {
    try { return clone_resource(source,kinoko_act_host_symbols()->texture_resource_vtable,false); }
    catch (...) { return 0; }
}
extern "C" KinokoActResource* __fastcall kinoko_method_clone_render_target(KinokoActResource* source, void*) {
    try { return clone_resource(source,kinoko_act_host_symbols()->render_target_vtable,false); }
    catch (...) { return 0; }
}
