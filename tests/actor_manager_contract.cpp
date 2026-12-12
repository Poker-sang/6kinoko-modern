#include "kinoko/animation_storage.h"
#include "kinoko/game_host.h"
#include "kinoko/renderer.h"
#include "kinoko/timer_events.h"
#include "kinoko/actor_manager.h"
#include "kinoko/actor_records.hpp"
#include "kinoko/actor_pool_dispatch.hpp"
#include "kinoko/actor_owner_list.h"
#include "kinoko/actor_priority.h"
#include "kinoko/native_buffer.h"
#include <array>
#include <vector>
#include <cstdio>
#include <cstdlib>
using namespace kinoko::actor;
namespace {
ManagerPrefix manager{};
KinokoActorPool* available_pool = nullptr;
int map_attempts = 0, pool_attempts = 0, cleanup_registrations = 0, layer_publications = 0;
std::array<ActorRecord,6> actors{};
std::vector<int> steps,motions,renders,retired,phases;
bool mutate=false, observe_retirement=false, clear_during_tick=false;
enum class RetirementAction { none, append, grow, reorder, reset, drain_owners };
RetirementAction retirement_action = RetirementAction::none;
std::vector<int> retirement_counts;
bool initialize_ok=true;
uint32_t next_handle=1;
KinokoActor *actor_at(size_t i) { return reinterpret_cast<KinokoActor *>(&actors[i]); }
KinokoActorManager *receiver() { return reinterpret_cast<KinokoActorManager *>(&manager); }
void require(bool ok) { if (!ok) std::abort(); }
bool pool_deleted = false;
KinokoActorPool* __fastcall delete_pool(KinokoActorPool* pool, void*, unsigned char flags) {
    require(pool == manager.pool && flags == 1 && !pool_deleted);
    pool_deleted = true;
    return pool;
}
KinokoActor *__fastcall acquire_pool(KinokoActorPool *,void *,uint32_t *handle) {
    *handle=next_handle; return actor_at(next_handle++-1);
}
int32_t __fastcall retire_pool(KinokoActorPool *,void *,uint32_t handle) {
    retired.push_back(handle);
    if (observe_retirement) {
        retirement_counts.push_back(manager.iteration_count);
        require(manager.iteration.begin[3]==actor_at(2));
        require(!actors[2].priority_entry);
    }
    if (handle == 1 && retirement_action == RetirementAction::append) {
        actors[5].owner_references=1; actors[5].priority=1;
        require(kinoko_actor_manager_reindex(receiver(),actor_at(5)));
    } else if (handle == 1 && retirement_action == RetirementAction::grow) {
        for (int i = 1; i <= 4; ++i) {
            actors[i].owner_references = 1;
            actors[i].release_pending = 0;
            actors[i].priority = i + 1;
            require(kinoko_actor_manager_reindex(receiver(), actor_at(i)));
        }
    } else if (handle == 1 && retirement_action == RetirementAction::reorder) {
        actors[3].priority = 30;
        require(kinoko_actor_manager_reindex(receiver(), actor_at(3)));
    } else if (handle == 1 && retirement_action == RetirementAction::reset) {
        retirement_action = RetirementAction::none;
        kinoko_actor_manager_reset(receiver());
    } else if (handle == 3 && retirement_action == RetirementAction::drain_owners) {
        retirement_action = RetirementAction::none;
        kinoko_actor_owner_list_clear(receiver());
    }
    return 1;
}
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"manager line %d: %s\n",__LINE__,#x);return 1; } } while(0)
}
extern "C" {
// Exercise the real startup path and containers without opening devices or archives.
void kinoko_trace(const char*) {}
void kinoko_trace_i32(const char*, int32_t) {}
void kinoko_graphics_initialize_runtime() {}
KinokoRenderer* kinoko_renderer_construct() { static KinokoRenderer renderer{}; return &renderer; }
void kinoko_initialize_texture_cache() {}
void kinoko_archive_initialize() {}
int32_t kinoko_register_stage_list_cleanup() { ++cleanup_registrations; return 0; }
int32_t kinoko_register_render_queue_cleanup() { ++cleanup_registrations; return 0; }
int32_t kinoko_register_sound_tree_cleanup() { ++cleanup_registrations; return 0; }
void kinoko_application_construct() {}
void kinoko_frame_timer_initialize() noexcept(false) {}
KinokoMapManager* kinoko_map_manager_construct(KinokoMapManager* map) { return ++map_attempts == 1 ? nullptr : map; }
void* kinoko_map_manager_containers(KinokoMapManager* map) { return map; }
void kinoko_actor_trace_render_layers(KinokoActorManager* owner) {
    require(owner == receiver());
    ++layer_publications;
}
const void* kinoko_actor_owner_methods() { static const int table = 1; return &table; }
const void* kinoko_actor_render_layer_methods() { static const int table = 2; return &table; }
KinokoActorPool* kinoko_actor_pool_create() { ++pool_attempts; return available_pool; }
KinokoActor* kinoko_actor_set_init_data(KinokoActor* a,const void*) { return a; }
int32_t kinoko_actor_initialize(KinokoActor *,KinokoActorManager *,const KinokoOwnedObjectWords *,float,float,float,const KinokoOwnedObjectWords *) { return initialize_ok; }
int32_t kinoko_collision_dispatch_all(KinokoActorManager *) { phases.push_back(1);return 0; }
void kinoko_actor_manager_refresh_collision(void) { phases.push_back(2); }
void kinoko_actor_manager_trace_actor(int32_t,KinokoActor *,KinokoCamera *,int32_t) {}
void kinoko_actor_tick(KinokoActor *actor) {
    auto &a=*reinterpret_cast<ActorRecord *>(actor);
    steps.push_back(a.id);
    if (clear_during_tick) { kinoko_actor_manager_reset(receiver()); return; }
    if (mutate && a.id==0) {
        manager.update_mask=2; // the next actor and motion see the new mask
        actors[2].release_pending=1;
        actors[3].priority=-1;
        require(kinoko_actor_manager_reindex(receiver(),actor_at(3)));
        require(kinoko_actor_manager_reindex(receiver(),actor_at(4))); // new actor, motion only
    }
}
void kinoko_actor_motion_host(KinokoActor *actor) { motions.push_back(reinterpret_cast<ActorRecord *>(actor)->id); }
int32_t kinoko_actor_render_host(KinokoActor *actor,KinokoCamera *) {
    const auto id=reinterpret_cast<ActorRecord *>(actor)->id;
    renders.push_back(id); return id+10;
}
}
int main() {
    const PoolMethods methods{delete_pool, acquire_pool, retire_pool};
    const auto* pool = &methods;
    int map_token{};
    KinokoActorManager* published = nullptr;
    const KinokoRuntimeBootSymbols boot{reinterpret_cast<KinokoMapManager*>(&map_token), receiver(), &published};
    CHECK(!kinoko_runtime_initialize_objects(nullptr) && !cleanup_registrations);
    CHECK(!kinoko_runtime_initialize_objects(&boot) && !published && !pool_attempts);
    CHECK(!kinoko_runtime_initialize_objects(&boot) && !published && pool_attempts == 1);
    CHECK(!manager.methods && !manager.owner_list && !manager.pool && !layer_publications);
    available_pool = reinterpret_cast<KinokoActorPool*>(&pool);
    CHECK(kinoko_runtime_initialize_objects(&boot) && published == receiver());
    CHECK(kinoko_runtime_initialize_objects(&boot) && layer_publications == 1);
    CHECK(cleanup_registrations == 3 && map_attempts == 2 && pool_attempts == 2);
    CHECK(manager.owner_list && manager.pool == available_pool && manager.actors.head);
    CHECK(manager.animations.head && manager.animation_lookup.owner && manager.textures.owner);
    const auto& layers = manager.render_layers;
    for (size_t i = 0; i < layers.size(); ++i) {
        CHECK(layers[i] && layers[i]->methods == kinoko_actor_render_layer_methods());
        CHECK(layers[i]->manager == receiver() && layers[i]->index == static_cast<int32_t>(i));
    }
    const int priorities[]{0xffff,-1,7,0x10000,7,0};
    for (size_t i=0;i<actors.size();++i) {
        actors[i].id=static_cast<int>(i);
        actors[i].pool_handle=static_cast<uint32_t>(i+1);
        actors[i].owner_references=1;
        actors[i].priority=priorities[i];
        actors[i].active=1;actors[i].update_group=2;
    }
    for (size_t i=0;i<5;++i) CHECK(kinoko_actor_manager_reindex(receiver(),actor_at(i)));
    CHECK(kinoko_actor_manager_refresh(receiver())==5);
    const int order[]{1,2,4,0,3};
    for (size_t i=0;i<5;++i) CHECK(manager.iteration.begin[i]==actor_at(order[i]));
    CHECK(layers[0]->begin==0 && layers[0]->end==1);
    CHECK(layers[1]->begin==1 && layers[1]->end==3);
    CHECK(layers[2]->begin==3 && layers[2]->end==4);
    CHECK(layers[3]->begin==4 && layers[3]->end==5);
    CHECK(kinoko_actor_manager_reindex(receiver(),actor_at(2)));
    CHECK(kinoko_actor_manager_refresh(receiver())==5);
    CHECK(manager.iteration.begin[1]==actor_at(4) && manager.iteration.begin[2]==actor_at(2));
    CHECK(kinoko_actor_manager_render_layer(receiver(),nullptr,1)==12);
    CHECK(!kinoko_actor_manager_render_layer(receiver(), nullptr, 4));
    layers[1]->end = 6;
    CHECK(!kinoko_actor_manager_render_layer(receiver(), nullptr, 1));
    CHECK((renders==std::vector<int>{4,2}));
    // The second allocation can fail after the iteration buffer has grown.
    kinoko_native_buffer_destroy(&manager.callback_candidates);
    manager.cleanup_pending = 1;
    CHECK(kinoko_actor_manager_refresh(receiver()) == 5);
    CHECK(manager.callback_candidates.begin &&
          manager.callback_candidates.end - manager.callback_candidates.begin >= 5);
    kinoko_priority_clear(&manager.actors);
    for (auto &actor:actors) actor.priority_entry=nullptr;
    for (size_t i=0;i<4;++i) { actors[i].priority=0;CHECK(kinoko_actor_manager_reindex(receiver(),actor_at(i))); }
    actors[4].priority=0;
    actors[0].update_group=1;
    manager.update_mask=1;
    mutate=true; observe_retirement=true;
    CHECK(kinoko_actor_manager_update(receiver(),nullptr)==4);
    observe_retirement=false;
    CHECK((retirement_counts==std::vector<int>{5}));
    CHECK((steps==std::vector<int>{0,1,2,3})); // deferred release until refresh
    CHECK((motions==std::vector<int>{3,1,4}));
    CHECK((retired==std::vector<int>{3}));
    CHECK((phases==std::vector<int>{1,2}));
    CHECK(actors[2].owner_references==1); // deferred retirement is not owner-list decrement
    actors[1].owner_references=2;
    kinoko_actor_manager_reset(receiver());
    CHECK(actors[1].owner_references==1 && manager.iteration_count==0);
    CHECK((retired==std::vector<int>{3,4,1,5}));
    const auto old_end=layers[3]->end;
    CHECK(kinoko_actor_manager_refresh(receiver())==0 && manager.cleanup_pending);
    CHECK(layers[3]->end==old_end); // empty refresh does not publish new ranges
    CHECK(!actors[0].priority_entry && !actors[1].priority_entry);
    actors[0].owner_references=1; actors[0].priority=0;
    CHECK(kinoko_actor_manager_reindex(receiver(),actor_at(0)));
    layers[0]->begin=17;
    CHECK(kinoko_actor_manager_refresh(receiver())==1 && layers[0]->begin==17);
    retirement_action = RetirementAction::append;
    const auto before_clear=retired.size();
    kinoko_actor_manager_reset(receiver());
    retirement_action = RetirementAction::none;
    CHECK(retired.size()==before_clear+2 && retired.back()==6);
    CHECK(actors[5].owner_references==0 && manager.iteration_count==0);
    initialize_ok=false;
    KinokoOwnedObjectWords empty{};
    CHECK(!kinoko_actor_manager_create(receiver(),&empty,0,0,0,&empty,nullptr));
    CHECK(retired.back()==1 && retired.size()==7); // 463CB6 failure cleanup
    // Restart from inside update stops this frame's remaining actor work.
    mutate=false; clear_during_tick=true; steps.clear(); motions.clear();
    CHECK(!actors[0].priority_entry);
    actors[0].owner_references=1;
    actors[0].update_group=1; manager.update_mask=1;
    CHECK(kinoko_actor_manager_reindex(receiver(),actor_at(0)));
    CHECK(kinoko_actor_manager_update(receiver(),nullptr)==0);
    CHECK((steps==std::vector<int>{0}) && motions.empty() && manager.cleanup_pending);
    clear_during_tick=false;
    // The last pending entry is gone before its retirement hook adds a successor.
    actors[0].release_pending = 1;
    actors[0].owner_references = 1;
    CHECK(kinoko_actor_manager_reindex(receiver(), actor_at(0)));
    retirement_action = RetirementAction::append;
    CHECK(kinoko_actor_manager_refresh(receiver()) == 1);
    CHECK(manager.iteration.begin[0] == actor_at(5) && manager.iteration_count == 1);
    CHECK(layers[3]->end == 1 && !manager.cleanup_pending);
    retirement_action = RetirementAction::none;
    kinoko_actor_manager_reset(receiver());

    // Five survivors exceed the storage allocated for two actors on either ABI.
    kinoko_native_buffer_destroy(&manager.iteration);
    kinoko_native_buffer_destroy(&manager.callback_candidates);
    actors[5].owner_references = 1;
    CHECK(kinoko_actor_manager_reindex(receiver(), actor_at(0)));
    CHECK(kinoko_actor_manager_reindex(receiver(), actor_at(5)));
    retirement_action = RetirementAction::grow;
    CHECK(kinoko_actor_manager_refresh(receiver()) == 5 && manager.iteration_count == 5);
    CHECK(manager.iteration.end - manager.iteration.begin >= 5);
    CHECK(manager.callback_candidates.end - manager.callback_candidates.begin >= 5);
    CHECK(manager.iteration.begin[0] == actor_at(5));
    for (int i = 1; i <= 4; ++i) CHECK(manager.iteration.begin[i] == actor_at(i));
    retirement_action = RetirementAction::none;
    kinoko_actor_manager_reset(receiver());

    // Reindex the saved successor behind its peer without changing the tree size.
    actors[0].priority = 0;
    actors[3].priority = 10;
    actors[4].priority = 20;
    for (auto i : {0, 3, 4}) {
        actors[i].owner_references = 1;
        CHECK(kinoko_actor_manager_reindex(receiver(), actor_at(i)));
    }
    retirement_action = RetirementAction::reorder;
    CHECK(kinoko_actor_manager_refresh(receiver()) == 2);
    CHECK(manager.iteration.begin[0] == actor_at(4) && manager.iteration.begin[1] == actor_at(3));
    CHECK(manager.iteration_count == 2 && layers[3]->end == 2);

    // A nested reset consumes the remaining owners, never the active hook twice.
    actors[0].release_pending = 0;
    CHECK(kinoko_actor_manager_reindex(receiver(), actor_at(0)));
    retirement_action = RetirementAction::reset;
    retired.clear();
    kinoko_actor_manager_reset(receiver());
    CHECK((retired == std::vector<int>{1, 5, 4}));
    CHECK(!actors[0].owner_references && !manager.actors.count && !manager.iteration_count);
    CameraBoundsRecord camera{};camera.bounds={0,0,10,10};
    actors[5].world_bounds={74,0,75,1};actors[5].active=0;
    CHECK(kinoko_actor_activate(actor_at(5),reinterpret_cast<KinokoCamera *>(&camera),64));
    actors[5].world_bounds.left=74.01f;actors[5].active=0;
    CHECK(!kinoko_actor_activate(actor_at(5),reinterpret_cast<KinokoCamera *>(&camera),64));
    kinoko_priority_destroy(&manager.actors);
    kinoko_native_buffer_destroy(&manager.iteration);
    kinoko_native_buffer_destroy(&manager.callback_candidates);
    for (auto* layer : layers) delete layer;
    kinoko_integer_vector_destroy(&manager.textures);
    kinoko_animation_list_destroy(&manager.animations);
    kinoko_animation_lookup_destroy(receiver());
    CHECK(kinoko_actor_owner_list_acquire(receiver()) == actor_at(1));
    CHECK(kinoko_actor_owner_list_acquire(receiver()) == actor_at(2));
    CHECK(kinoko_actor_owner_list_size(receiver()) == 2);
    ++actors[1].owner_references;
    const auto before_delete = retired.size();
    retirement_action = RetirementAction::drain_owners;
    kinoko_method_actor_owner_delete(receiver(), nullptr, 0);
    CHECK(retirement_action == RetirementAction::none);
    CHECK(pool_deleted && !manager.pool && !manager.owner_list);
    CHECK(actors[1].owner_references == 1 && !actors[2].owner_references);
    CHECK(retired.size() == before_delete + 1 && retired.back() == 3);
    std::puts("PASS: priority partitions, stable reinsertion, callback masks, deferred ownership and creation failure");
    return 0;
}
