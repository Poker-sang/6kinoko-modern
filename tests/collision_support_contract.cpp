// Real broad/narrow collision queries; only resource lookup and script-parent
// publication are fixture ports. No game, VM, or proprietary data is needed.
#include "kinoko/actor_records.hpp"
#include "kinoko/actor_methods.h"
#include "kinoko/collision_records.hpp"
#include "kinoko/map_layout_records.hpp"
#include "kinoko/map_manager_records.hpp"
#include "kinoko/map_containers.h"
#include "kinoko/act_runtime.h"
#include "kinoko/native_buffer.h"
#include "kinoko/native_control.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"collision support line %d: %s\n",__LINE__,#x); std::abort(); } } while (0)
namespace {
using kinoko::actor::ActorRecord;
using kinoko::collision::ActorReference;
using kinoko::collision::StateRecord;
using kinoko::map::ChipDefinition;
using kinoko::map::LayerRecord;
using kinoko::map::LayoutRecord;
using kinoko::map::Placement;
kinoko_mcd_chip chip{};
kinoko_mcd_data data{};
KinokoActor* selected_parent = nullptr;
KinokoActor* actor(ActorRecord& record) { return reinterpret_cast<KinokoActor*>(&record); }

struct Fixture {
    static constexpr std::size_t capacity = 9;
    std::array<ActorRecord,capacity> proxies{};
    std::array<LayerRecord,capacity> layers{};
    std::array<LayoutRecord,capacity> maps{};
    std::array<Placement,capacity> placements{};
    std::array<KinokoActLayout*,capacity> layouts{};
    std::array<ActorReference,capacity> parents{};
    std::array<int32_t,capacity> ends{};
    StateRecord state{};
    ActorRecord rider{};
    Fixture() {
        for (std::size_t i=0;i<capacity;++i) {
            auto** slot=static_cast<KinokoActor**>(std::malloc(sizeof(KinokoActor*)));
            CHECK(slot); *slot=actor(proxies[i]);
            parents[i].slot=slot;
            CHECK(kinoko_native_control_create(&parents[i].control,slot) && parents[i].control);
            kinoko_native_add_weak(parents[i].control);
            layers[i].visible=1;
            placements[i].chip_id=7; placements[i].top=16;
            maps[i].owning_layer=reinterpret_cast<KinokoActLayer*>(&layers[i]);
            maps[i].placements={&placements[i],&placements[i]+1,nullptr};
            maps[i].max_chip_width=32; maps[i].max_chip_height=16;
            layouts[i]=reinterpret_cast<KinokoActLayout*>(&maps[i]);
        }
        state.layouts={layouts.data(),layouts.data()+3,nullptr};
        state.map_parents={parents.data(),parents.data()+3,nullptr};
        state.layer_hit_ends={ends.data(),ends.data()+3,nullptr};
        rider.collision_mask=1;
        rider.chip_cache_storage.fill(0xa7);
    }
    ~Fixture() {
        kinoko_native_buffer_destroy(&state.hits);
        for (auto& parent:parents) {
            kinoko_native_release_weak(parent.control);
            kinoko_native_release_strong(parent.control);
        }
    }
    KinokoCollisionState* collision() { return reinterpret_cast<KinokoCollisionState*>(&state); }
    void move() {
        rider.x=12; rider.y=16; rider.world_bounds={8,0,16,16};
        selected_parent=nullptr;
        CHECK(kinoko_collision_move_actor(collision(),actor(rider),0,1)==1);
        CHECK(rider.hits[3]==1 && rider.y==16);
        for (const auto& parent:parents) CHECK(parent.control->strong==1);
    }
};
}

extern "C" {
void kinoko_trace_i32(const char*,int32_t) {}
kinoko_mcd_data* kinoko_map_query_chip_data(KinokoActLayout*) { return &data; }
kinoko_mcd_chip* kinoko_mcd_find_chip(kinoko_mcd_data*,uint32_t id) { return id==7 ? &chip : nullptr; }
KinokoActor* kinoko_actor_create_collision_proxy(KinokoActorManager*) { std::abort(); }
int32_t kinoko_actor_reset_priority(KinokoActor*,int32_t) { std::abort(); }
void kinoko_actor_set_collision_parent(KinokoActor*,KinokoActor* parent) { selected_parent=parent; }
KinokoRenderLayerMethods kinoko_map_render_layer_methods_storage{};
}

int main() {
    ChipDefinition definition{};
    definition.chip_id=7; definition.width=32; definition.height=16; definition.flags=0x1000;
    std::memcpy(chip.bytes,&definition,sizeof(definition));
    Fixture fixture;
    fixture.move();
    CHECK(selected_parent==actor(fixture.proxies[0]));
    CHECK(fixture.ends[0]==1 && fixture.ends[1]==2 && fixture.ends[2]==3);

    // Reuse the prior query's boundaries after hiding its first support layer.
    fixture.layers[0].visible=0;
    fixture.move();
    CHECK(selected_parent==actor(fixture.proxies[1]));
    CHECK(fixture.ends[0]==0 && fixture.ends[1]==1 && fixture.ends[2]==2);
    fixture.maps[0].owning_layer=nullptr;
    fixture.ends[0]=7;
    fixture.move();
    CHECK(selected_parent==actor(fixture.proxies[1]) && fixture.ends[0]==0);

    // A visible non-supporting hit precedes a hidden middle layer; support
    // belongs to the last layer, even though the middle layer once had hits.
    fixture.maps[0].owning_layer=reinterpret_cast<KinokoActLayer*>(&fixture.layers[0]);
    fixture.layers[0].visible=1;
    fixture.move();
    fixture.placements[0].top=40; fixture.layers[1].visible=0;
    fixture.move();
    CHECK(selected_parent==actor(fixture.proxies[2]));
    CHECK(fixture.ends[0]==1 && fixture.ends[1]==1 && fixture.ends[2]==2);

    // Actor hits follow map hits and must not acquire a hidden map's parent.
    for (auto& layer:fixture.layers) layer.visible=0;
    ActorRecord platform{};
    platform.collision_group=2; platform.world_bounds={0,16,32,32};
    platform.collision_chip=chip.bytes; platform.collision_placement=&fixture.placements[2];
    KinokoActor* candidates[]={actor(platform)};
    fixture.state.actors={candidates,candidates+1,nullptr}; fixture.state.actor_count=1;
    fixture.rider.collision_mask=3;
    fixture.move();
    CHECK(selected_parent==nullptr);
    CHECK(fixture.ends[0]==0 && fixture.ends[1]==0 && fixture.ends[2]==0);

    // The ninth registered layer is queried with a fresh scan hint, without
    // using the event-query bytes that follow the Actor's eight stored hints.
    fixture.state.actor_count=0; fixture.rider.collision_mask=1;
    fixture.state.layouts.end=fixture.layouts.data()+Fixture::capacity;
    fixture.state.map_parents.end=fixture.parents.data()+Fixture::capacity;
    fixture.state.layer_hit_ends.end=fixture.ends.data()+Fixture::capacity;
    fixture.layers[8].visible=1;
    const auto event_cache=fixture.rider.chip_cache_storage;
    fixture.move();
    CHECK(selected_parent==actor(fixture.proxies[8]) && fixture.ends[8]==1);
    CHECK(fixture.rider.chip_cache_storage==event_cache);
    CHECK(kinoko_collision_chip_flags(fixture.collision(),actor(fixture.rider))==definition.flags);
    CHECK(kinoko_collision_has_chip(fixture.collision(),actor(fixture.rider),8,0,16,16)==1);
    CHECK(fixture.rider.chip_cache_storage==event_cache);

    // The eighth hint remains persistent and keeps its normal forward/backward
    // order. The uncached ninth query finds the same two placements from zero.
    Placement pair[2]{};
    for (int i=0;i<2;++i) { pair[i].chip_id=7; pair[i].left=i*16; pair[i].top=16; }
    fixture.maps[8].placements={pair,pair+2,nullptr};
    fixture.rider.collision_scan_cache[7]=1;
    int32_t count=0;
    CHECK(kinoko_collision_query_actor_map(fixture.collision(),fixture.layouts[8],actor(fixture.rider),7,&count));
    CHECK(count==2 && fixture.state.hits.begin[0].index==1 && fixture.state.hits.begin[1].index==0);
    CHECK(fixture.rider.collision_scan_cache[7]==0);
    count=0;
    CHECK(kinoko_collision_query_actor_map(fixture.collision(),fixture.layouts[8],actor(fixture.rider),8,&count));
    CHECK(count==2 && fixture.state.hits.begin[0].layout==&pair[0] && fixture.state.hits.begin[1].layout==&pair[1]);
    CHECK(fixture.rider.chip_cache_storage==event_cache);

    auto& output = fixture.state.hits;
    const auto prior = output;
    int32_t invalid_count = -1;
    CHECK(!kinoko_map_collision_append(fixture.collision(), &invalid_count, chip.bytes, pair, 0));
    CHECK(invalid_count == -1 && output.begin == prior.begin && output.end == prior.end);
    CHECK(output.begin[0].layout == &pair[0] && output.begin[1].layout == &pair[1]);
    ++output.begin;
    CHECK(!kinoko_native_buffer_ensure(&output, sizeof(*output.begin)));
    output = prior;

    // A first hit at index one can become stale as soon as a shorter layout
    // takes over the same actor slot. An empty layout must leave the hint alone.
    auto& hint = fixture.rider.collision_scan_cache[7];
    const auto query_slot = [&](KinokoActLayout* layout) {
        int32_t hits = 0;
        CHECK(kinoko_collision_query_actor_map(fixture.collision(), layout, actor(fixture.rider), 7, &hits));
        return hits;
    };
    pair[0].left = INT32_MIN;
    fixture.layers[8].position_x = -1.25f;
    CHECK(query_slot(fixture.layouts[8]) == 1 && output.begin[0].index == 1 && hint == 1);
    CHECK(pair[1].fractional_left == 14.75f);
    auto& shorter = fixture.maps[7].placements;
    shorter.end = shorter.begin;
    CHECK(query_slot(fixture.layouts[7]) == 0 && hint == 1);
    shorter.end = shorter.begin + 1;
    CHECK(query_slot(fixture.layouts[7]) == 1 && output.begin[0].layout == shorter.begin && hint == 0);

    // A positive offset can push the starting placement past INT32_MAX.
    // The backward pass must still reach the first placement.
    pair[0].left = 0;
    pair[1].left = INT32_MAX;
    fixture.layers[8].position_x = 1.5f;
    hint = 1;
    CHECK(query_slot(fixture.layouts[8]) == 1 && output.begin[0].index == 0 && hint == 0);
    pair[1].left = 16;
    fixture.layers[8].position_x = 0;

    // Growth must reject an overrun of the current allocation, even if it would fit afterwards.
    kinoko::collision::HitBuffer small{};
    CHECK(kinoko_native_buffer_resize(&small, sizeof(*small.begin)));
    const auto valid = small;
    small.end = reinterpret_cast<KinokoCollisionRecord*>(reinterpret_cast<uintptr_t>(small.end) + sizeof(*small.begin));
    CHECK(!kinoko_native_buffer_ensure(&small, 2 * sizeof(*small.begin)));
    CHECK(small.begin == valid.begin && small.storage_owner == valid.storage_owner);
    kinoko_native_buffer_destroy(&small);

    kinoko::map::ManagerRecord events{};
    auto* manager = reinterpret_cast<KinokoMapManager*>(&events);
    kinoko_map_containers_construct(manager);
    for (auto* layout : fixture.layouts) kinoko_map_append_event(manager, layout);
    alignas(ActorRecord) std::array<unsigned char, sizeof(ActorRecord) + sizeof(int32_t)> bytes{};
    auto* subject = reinterpret_cast<KinokoActor*>(bytes.data());
    const kinoko::actor::ActorView view(subject);
    view.set(&ActorRecord::x, 12.25f);
    view.set(&ActorRecord::y, 16.75f);
    CHECK(kinoko_collision_event_at_actor(manager, subject, 7) == 0);
    int32_t eighth_count = 0;
    std::memcpy(&eighth_count, view.bytes(&ActorRecord::chip_cache_storage) + 7 * sizeof(int32_t), sizeof(eighth_count));
    CHECK(events.last_id == 7 && eighth_count == 1);
    const auto after_eighth = bytes;
    events.last_id = -1;
    CHECK(kinoko_collision_event_at_actor(manager, subject, 8) == 0);
    CHECK(events.last_id == 7 && bytes == after_eighth);
    CHECK(kinoko_collision_event_at_actor(manager, subject, UINT32_MAX) == 0);
    CHECK(events.last_id == -1 && bytes == after_eighth);
    // Stock vector layers can be registered with no placements and sentinel extents.
    fixture.maps[7].placements = {};
    fixture.maps[7].max_chip_width = fixture.maps[7].max_chip_height = INT32_MIN;
    events.last_id = 7;
    CHECK(kinoko_collision_event_at_actor(manager, subject, 7) == 0);
    std::memcpy(&eighth_count, view.bytes(&ActorRecord::chip_cache_storage) + 7 * sizeof(int32_t), sizeof(eighth_count));
    CHECK(events.last_id == -1 && eighth_count == 0);

    // Both points are exact floats. A 128-wide tile crosses the upper signed
    // boundary, and the search window crosses the lower one at INT32_MIN.
    definition.width = definition.height = 128;
    std::memcpy(chip.bytes, &definition, sizeof(definition));
    fixture.maps[7].max_chip_width = fixture.maps[7].max_chip_height = 128;
    fixture.maps[7].placements = {pair, pair + 1, nullptr};
    for (int32_t origin : {INT32_MIN, INT32_MAX - 127}) {
        pair[0].left = pair[0].top = origin;
        view.set(&ActorRecord::x, static_cast<float>(origin));
        view.set(&ActorRecord::y, static_cast<float>(origin));
        CHECK(kinoko_collision_event_at_actor(manager, subject, 7) == 0 && events.last_id == 7);
        const float edge = static_cast<float>(static_cast<int64_t>(origin) + 128);
        CHECK(events.last_bounds.right == edge && events.last_bounds.bottom == edge);
    }
    kinoko_map_containers_destroy(manager);
    std::puts("PASS: visible map support ownership, actor hits, and collision and event layers beyond eight");
}
