// Compile-only handoff: no game or local contract execution by the agent.
#include "kinoko/map_chip_cache.hpp"
#include "kinoko/act_host.h"
#include "kinoko/map_render.h"
#include "kinoko/act_runtime.h"
#include "kinoko/graphics_device.h"
#include "kinoko/graphics_types.hpp"
#include "kinoko/quad_render.h"
#include "kinoko/texture_store.h"
#include "kinoko/native_buffer.h"
#include "allocation_failure.hpp"
#include <cstdio>
#include <cstring>
#include <cstdlib>
using namespace kinoko::map;
extern "C" {
unsigned char kinoko_chip_quad_methods_storage,kinoko_color_methods_storage,kinoko_map_layout_methods_storage,kinoko_map_color_methods_storage;
KinokoGraphics kinoko_graphics{};
KinokoTextureSlot kinoko_texture_slots[KINOKO_TEXTURE_CAPACITY]{};
kinoko_mcd_data *kinoko_map_cached_chip_data(KinokoActLayout *layout) {
    if(!layout) return nullptr;
    const auto *resource=LayoutView(layout).get(&LayoutRecord::cached_chip_resource);
    return resource ? kinoko::act::chip_resource(const_cast<KinokoActResource*>(resource)).data.get() : nullptr;
}
kinoko_mcd_data *kinoko_map_query_chip_data(KinokoActLayout *layout) { return kinoko_map_cached_chip_data(layout); }
kinoko_mcd_chip *kinoko_mcd_find_chip(kinoko_mcd_data *data,uint32_t id) {
    if(data) for(uint32_t i=0;i<data->chip_count;++i) if(data->chips[i].chip_id==id) return data->chips+i;
    return nullptr;
}
kinoko_mcd_texture *kinoko_mcd_find_texture(kinoko_mcd_data *data,uint32_t id) {
    if(data) for(uint32_t i=0;i<data->texture_count;++i) if(data->textures[i].texture_id==id) return data->textures+i;
    return nullptr;
}
void kinoko_trace_i32(const char*,int32_t) {}
const KinokoActHostSymbols *kinoko_act_host_symbols() {
    static KinokoActHostSymbols symbols{};
    symbols.map_layout_vtable = &kinoko_map_layout_methods_storage;
    symbols.map_view_vtable = &kinoko_map_color_methods_storage;
    symbols.color_vtable = &kinoko_color_methods_storage;
    symbols.chip_quad_vtable = &kinoko_chip_quad_methods_storage;
    return &symbols;
}
int32_t kinoko_render_set_depth(int32_t,int32_t) { return 0; }
int32_t kinoko_render_set_alpha(int32_t,int32_t) { return 0; }
int32_t kinoko_render_set_blend(int32_t) { return 0; }
int32_t kinoko_texture_bind_stage(int32_t,int32_t) { return 0; }
int32_t kinoko_quad_submit(KinokoQuad*,float,float) { return 0; }
}
static void __fastcall world(KinokoActLayer*,void*,float *x,float *y,float *z) { *x=3;*y=4;*z=0; }
static const ChipDefinition *definition(kinoko_mcd_chip &chip) { return reinterpret_cast<const ChipDefinition*>(chip.bytes); }
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"MCD line %d\n",__LINE__);return 1; } } while(0)
int main() {
    kinoko_mcd_chip chips[4]{};
    const uint32_t ids[]={9,2,0,1};
    for(int i=0;i<4;++i) {
        chips[i].chip_id=ids[i];ChipDefinition value{};
        value.chip_id=ids[i];value.texture_id=10;value.width=16;value.height=24;
        std::memcpy(chips[i].bytes,&value,sizeof(value));
    }
    kinoko_mcd_texture textures[]={{10,1},{11,2}};
    kinoko_mcd_data data{4,chips,2,textures};
    kinoko::act::ChipResource resource{};resource.data=std::shared_ptr<kinoko_mcd_data>(&data, [](auto*){});
    LayoutRecord map{};map.maximum_chip_id=-1;
    map.cached_chip_resource=reinterpret_cast<KinokoActResource*>(&resource);
    auto *layout=reinterpret_cast<KinokoActLayout*>(&map);
    kinoko_texture_slots[1]={nullptr,64,64};kinoko_texture_slots[2]={nullptr,128,128};
    rebuild_chip_index(layout);
    CHECK(map.chip_indices.end-map.chip_indices.begin==10);
    CHECK(map.chip_indices.begin[0]==0 && map.chip_indices.begin[1]==1 && map.chip_indices.begin[9]==3);
    CHECK(map.chip_indices.begin[3]==-1 && map.chip_definitions.begin[1].chip_id==1);
    CHECK(find_chip_sprite(layout,definition(chips[2]))==nullptr); // index zero falls back
    CHECK(find_chip_sprite(layout,definition(chips[3]))!=nullptr);
    CHECK(map.chip_sprite_count==10 && map.chip_sprites.begin[1].valid==1);
    CHECK(map.chip_sprites.begin[1].quad.vertices[3].u==0.25f);
    map.chip_sprites.begin[1].quad.positions[0].x=91; // unchanged definition is a cache hit
    CHECK(find_chip_sprite(layout,definition(chips[3]))->positions[0].x==91);
    ChipView(chips[3].bytes).set(&ChipDefinition::flags,uint32_t{123});
    CHECK(find_chip_sprite(layout,definition(chips[3]))->positions[0].x==0);
    CHECK(set_chip_rectangle(layout,1,16,8,32,16));
    CHECK(set_chip_rectangle(layout,1,32,8,16,16)); // duplicate pointers, latest definition
    CHECK(map.changed_chips.end-map.changed_chips.begin==2);
    CHECK(map.chip_definitions.begin[1].source_left==32);
    CHECK(map.chip_sprites.begin[1].definition.source_left==0); // deferred until update
    struct Methods { void *prefix[7];decltype(&world) position; } methods{{},world};
    LayerRecord layer{};layer.methods=reinterpret_cast<const unsigned char*>(&methods);
    layer.resource=map.cached_chip_resource;map.owning_layer=reinterpret_cast<KinokoActLayer*>(&layer);
    CHECK(kinoko_map_update_visible(layout,0,0,100,100)==0); // invisible owner keeps queue
    CHECK(map.changed_chips.end-map.changed_chips.begin==2);
    layer.visible=1;
    map.render_scan_cache = INT32_MIN;
    CHECK(kinoko_map_update_visible(layout,0,0,100,100)==0); // flush even with no visible placements
    CHECK(map.render_scan_cache == INT32_MIN);
    CHECK(map.changed_chips.end==map.changed_chips.begin);
    CHECK(map.chip_sprites.begin[1].quad.vertices[0].u==0.5f);
    CHECK(!set_chip_rectangle(layout,9,7,8,9,10)); // ID >= definition count: mutates then fails
    CHECK(ChipView(chips[0].bytes).get(&ChipDefinition::source_left)==7);
    CHECK(map.changed_chips.end==map.changed_chips.begin);
    CHECK(!set_chip_rectangle(layout,0,4,5,6,7)); // sorted index zero: same mutation-before-failure
    CHECK(ChipView(chips[2].bytes).get(&ChipDefinition::width)==6);
    CHECK(!set_chip_rectangle(layout,77,1,2,3,4));
    ChipView(chips[3].bytes).set(&ChipDefinition::texture_id,uint32_t{99});
    CHECK(find_chip_sprite(layout,definition(chips[3]))==nullptr && !map.chip_sprites.begin[1].valid);
    textures[1].texture_id=99;
    CHECK(find_chip_sprite(layout,definition(chips[3]))->texture==2); // retry missing texture
    CHECK(set_chip_rectangle(layout,1,16,0,32,16));
    Placement placement{};placement.chip_id=1;placement.visible=1;placement.alpha=0.5f;placement.left=10;placement.top=20;
    kinoko_native_buffer_replace(&map.placements, &placement, sizeof(placement));
    map.alpha=1;map.scale=2;map.max_chip_width=map.max_chip_height=32;
    CHECK(kinoko_map_update_visible(layout,0,0,100,100)==0 && map.render_count==1);
    CHECK(map.render_scan_cache == 0);
    CHECK(map.render_quads.begin[0].positions[0].x==26 && map.render_quads.begin[0].positions[0].y==48);
    CHECK(map.render_quads.begin[0].vertices[0].color==0x7fffffffu);
    CHECK(map.chip_sprites.begin[1].quad.positions[0].x==0 && map.chip_sprites.begin[1].quad.vertices[0].color==0xffffffffu);
    kinoko::test::allocations_before_failure = 0;
    CHECK(kinoko_map_update_visible(layout,0,0,100,100) == kinoko::graphics::error_failure);
    CHECK(kinoko::test::allocations_before_failure == -1 && map.render_count == 0);
    CHECK(kinoko_map_update_visible(layout,0,0,100,100) == 0 && map.render_count == 1);
    CHECK(set_chip_rectangle(layout,1,32,0,32,16));
    CHECK(!kinoko_clone_map_layout(nullptr, nullptr));
    // Fail on the last buffer after earlier clone allocations have succeeded.
    const auto indices = map.chip_indices;
    map.chip_indices.begin = nullptr;
    CHECK(!kinoko_clone_map_layout(layout, nullptr));
    map.chip_indices = indices;
    map.chip_indices.end = indices.begin;
    ++map.chip_indices.begin;
    CHECK(!kinoko_clone_map_layout(layout, nullptr));
    map.chip_indices = indices;
    CHECK(map.chip_indices.begin[1] == 1 && map.chip_sprites.begin[1].valid);
    auto* cloned_layout = kinoko_clone_map_layout(layout, nullptr);
    CHECK(cloned_layout);
    auto* clone = reinterpret_cast<LayoutRecord*>(cloned_layout);
    CHECK(clone->chip_sprites.begin!=map.chip_sprites.begin && clone->chip_definitions.begin!=map.chip_definitions.begin);
    CHECK(clone->changed_chips.begin!=map.changed_chips.begin && clone->changed_chips.begin[0]==map.changed_chips.begin[0]);
    CHECK(clone->cached_chip_resource==map.cached_chip_resource && clone->suppress_next_binding==1);
    kinoko_clear_map_layout(cloned_layout);
    std::free(clone);
    CHECK(map.chip_sprites.begin[1].valid && map.changed_chips.begin[0]==definition(chips[3]));
    flush_changed_chips(layout);
    auto *previous=map.chip_sprites.begin;
    map.maximum_chip_id = 0;
    CHECK(!prepare_placements(layout)); // An out-of-range ID cannot cross a host entry as an exception.
    map.maximum_chip_id = -1;
    kinoko::test::allocations_before_failure = 0;
    CHECK(!prepare_placements(layout) && kinoko::test::allocations_before_failure == -1);
    CHECK(prepare_placements(layout) && map.maximum_chip_id == 9);
    CHECK(map.chip_sprites.begin==previous && map.chip_definitions.begin[1].source_left==32);
    CHECK(map.max_chip_width==32 && map.max_chip_height==16);
    CHECK(map.chip_right==42 && map.chip_bottom==36);
    CHECK(set_chip_rectangle(layout,1,0,0,0,-16)); // signed/zero dimensions are valid original inputs
    flush_changed_chips(layout);
    CHECK(map.chip_sprites.begin[1].quad.positions[3].y==-16);
    kinoko_clear_map_layout(layout);
    CHECK(!map.chip_sprites.begin && !map.chip_definitions.begin && !map.changed_chips.begin && !map.chip_indices.begin);
    CHECK(resource.data.get()==&data && textures[0].handle==1); // cache never owns MCD/textures

    // Two definitions for ID zero produce index 1 but only one sprite slot.
    kinoko_mcd_chip duplicates[] = {chips[2], chips[2]};
    data.chips = duplicates;
    data.chip_count = 2;
    LayoutRecord repeated{};
    repeated.maximum_chip_id = -1;
    repeated.cached_chip_resource = reinterpret_cast<KinokoActResource*>(&resource);
    auto* repeated_layout = reinterpret_cast<KinokoActLayout*>(&repeated);
    rebuild_chip_index(repeated_layout);
    CHECK(repeated.chip_indices.begin[0] == 1);
    CHECK(refresh_chip_sprite(repeated_layout, definition(duplicates[0])) == kinoko::graphics::error_failure);
    CHECK(repeated.chip_sprite_count == 1 && !repeated.chip_sprites.begin[0].valid);
    CHECK(!find_chip_sprite(repeated_layout, definition(duplicates[1])));
    repeated.owning_layer = reinterpret_cast<KinokoActLayer*>(&layer);
    placement.chip_id = 0;
    Placement pair[] = {placement, placement};
    kinoko_native_buffer_replace(&repeated.placements, pair, sizeof(pair));
    kinoko_mcd_texture* missing = nullptr;
    kinoko_native_buffer_replace(&repeated.texture_references, &missing, sizeof(missing));
    CHECK(kinoko_map_update_visible(repeated_layout,0,0,100,100) == 0 && repeated.render_count == 2);
    CHECK(repeated.render_quads.begin[0].texture == 0);
    CHECK(repeated.render_quads.begin[1].texture == textures[0].handle);

    repeated.chip_definitions.end = repeated.chip_definitions.begin + 1;
    CHECK(!set_chip_rectangle(repeated_layout,0,17,0,8,8));
    CHECK(ChipView(duplicates[0].bytes).get(&ChipDefinition::source_left) == 17 && !repeated.changed_chips.begin);
    kinoko_clear_map_layout(repeated_layout);
    return 0;
}
