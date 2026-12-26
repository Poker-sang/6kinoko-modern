#include "kinoko/runtime_util.hpp"
#include "kinoko/act_method_dispatch.hpp"
#include "graphics_draw_state.hpp"
#include "kinoko/graphics_device.h"
#include "kinoko/quad_render.h"
#include "kinoko/map_render.h"
#include "kinoko/map_chip_cache.hpp"
#include "kinoko/map_layout_records.hpp"
#include "kinoko/map_query.hpp"
#include "kinoko/act_host.h"
#include "kinoko/native_buffer.h"
#include "kinoko/texture_store.h"
#include "kinoko/diagnostics.h"

#include "kinoko/graphics_api.hpp"
#include <algorithm>
#include <exception>
#include <vector>
#include <cstring>

namespace {
using namespace kinoko::map;
using namespace kinoko::render;
struct VisibleChip { kinoko_mcd_chip *chip; Placement *placement; int32_t index; };

Position3 world_position(KinokoActLayer *layer) {
    Position3 result{};
    // Original virtual GetWorldPosition (+28), not a guessed parent traversal.
    kinoko::act::LayerMethods(layer).position(&result.x,&result.y,&result.z);
    return result;
}
}

extern "C" int32_t kinoko_map_update_visible(KinokoActLayout *layout,
    int32_t left, int32_t top, int32_t right, int32_t bottom) {
    if (!layout) return kinoko::graphics::error_failure;
    const LayoutView map(layout);
    auto *layer=map.get(&LayoutRecord::owning_layer);
    if (!layer) return kinoko::graphics::error_failure;
    if (!LayerView(layer).get(&LayerRecord::visible)) return 0;
    auto *data=kinoko_map_query_chip_data(layout);
    layer=map.get(&LayoutRecord::owning_layer);
    if (!data || !layer || LayerView(layer).get(&LayerRecord::resource) !=
        map.get(&LayoutRecord::cached_chip_resource)) return kinoko::graphics::error_failure;

    flush_changed_chips(layout);
    std::vector<VisibleChip> visible;
    auto cache=map.get(&LayoutRecord::render_scan_cache);
    // The render layer still calls Draw when Update fails.
    map.set(&LayoutRecord::render_count,int32_t{0});
    try {
        if (!query_visible(layout, &cache, left, top, right, bottom,
            [&](kinoko_mcd_chip* chip, Placement* record, int32_t index) {
                visible.push_back({chip, record, index});
                return true;
            })) return kinoko::graphics::error_failure;
    } catch (const std::exception&) {
        return kinoko::graphics::error_failure;
    }
    map.set(&LayoutRecord::render_scan_cache,cache);
    if (visible.empty()) return 0;
    if (visible.size() > INT32_MAX/sizeof(QuadRecord)) return kinoko::graphics::error_failure;
    auto buffer=map.view(&LayoutRecord::render_quads);
    if (!kinoko_native_buffer_resize((void*)(buffer.data()), static_cast<uint32_t>(visible.size()*sizeof(QuadRecord)))) return kinoko::graphics::error_failure;
    const auto origin=world_position(layer);
    const float scale=map.get(&LayoutRecord::scale);
    auto *output=buffer.get(&QuadBuffer::begin);
    const auto references = map.get(&LayoutRecord::texture_references);
    const auto reference_count = checked_buffer_count(references).value_or(0);
    for (size_t i=0;i<visible.size();++i) {
        const QuadView quad(output+i);
        quad.clear(); // invisible/missing textures keep their ordered slot
        const auto record=PlacementView(visible[i].placement).load();
        if (!record.visible) continue;
        const auto chip=ChipView(visible[i].chip->bytes).load();
        const auto *definition=reinterpret_cast<const ChipDefinition *>(visible[i].chip->bytes);
        if (const auto *cached=find_chip_sprite(layout,definition)) {
            // 42B3F0 copies the sprite payload, preserving destination identity.
            const auto identity=quad.get(&QuadRecord::vtable);
            std::memcpy(output+i,cached,sizeof(QuadRecord));
            quad.set(&QuadRecord::vtable,identity);
        } else {
            // Appended placements may lack a binding. A bound null is intentional.
            const auto index = visible[i].index;
            auto* texture = index < reference_count ? references.begin[index] :
                kinoko_mcd_find_texture(data, chip.texture_id);
            if (!texture || !initialize_chip_quad(output+i,texture->handle,definition)) continue;
        }
        // 434DC7/434DDA store integer subtraction + world origin before translation.
        const float x=static_cast<float>(static_cast<double>(record.left)-left+origin.x);
        const float y=static_cast<float>(static_cast<double>(record.top)-top+origin.y);
        auto positions=quad.get(&QuadRecord::positions);
        for (auto &position:positions) {
            position.x+=x; position.y+=y; position.z+=origin.z;
            position.x*=scale; position.y*=scale; position.z*=scale;
        }
        quad.set(&QuadRecord::positions,positions);
        const auto alpha=std::clamp(static_cast<int32_t>(record.alpha*map.get(&LayoutRecord::alpha)*255.0f),0,255);
        auto vertices=quad.get(&QuadRecord::vertices);
        for (auto &vertex:vertices) vertex.color=(vertex.color&0x00ffffffu)|(static_cast<uint32_t>(alpha)<<24);
        quad.set(&QuadRecord::vertices,vertices);
    }
    map.set(&LayoutRecord::render_count,static_cast<int32_t>(visible.size()));
    kinoko_trace_i32("map:update-draw-records",static_cast<int32_t>(visible.size()));
    return 0;
}

extern "C" int32_t kinoko_map_draw_visible(KinokoActLayout *layout,float x,float y) {
    if (!layout) return kinoko::graphics::error_failure;
    const LayoutView map(layout);
    auto *layer=map.get(&LayoutRecord::owning_layer);
    if (!layer) return kinoko::graphics::error_failure;
    const LayerView owner(layer);
    if (!owner.get(&LayerRecord::visible)) return 0;
    if (!owner.get(&LayerRecord::resource) || owner.get(&LayerRecord::resource)!=
        map.get(&LayoutRecord::cached_chip_resource)) return kinoko::graphics::error_failure;
    auto *device=kinoko_graphics.device;
    if (!device) return kinoko::graphics::error_failure; // inherited unavailable-device boundary
    kinoko::render::GraphicsDrawState saved(device,kinoko::render::ScopeKind::map_wrap);
    kinoko_render_set_depth(0,0);
    kinoko_render_set_blend(1);
    kinoko_render_set_alpha(1,0);
    const auto blend=map.get(&LayoutRecord::blend);
    if (blend>=1 && blend<=4) kinoko_render_set_blend(blend);
    auto *quads=map.get(&LayoutRecord::render_quads).begin;
    for (int32_t index=0;index<map.get(&LayoutRecord::render_count);++index) {
        if (QuadView(quads+index).get(&QuadRecord::texture))
            kinoko_quad_submit(reinterpret_cast<KinokoQuad *>(quads+index),x,y);
    }
    kinoko_texture_bind_stage(0,0);
    saved.restore();
    return 0; // original ignores per-quad kinoko::graphics::Result and continues
}


extern "C" KinokoActLayer *__fastcall kinoko_act_layer_world_position(
    KinokoActLayer *layer, void *, float *x, float *y, float *z) {
    if (!x || !y || !z) return layer;
    *x=*y=*z=0.0f;
    while (layer) {
        const LayerView current(layer);
        *x=current.get(&LayerRecord::position_x)+*x;
        *y=current.get(&LayerRecord::position_y)+*y;
        *z=current.get(&LayerRecord::position_z)+*z;
        layer=current.get(&LayerRecord::parent);
    }
    return layer;
}
