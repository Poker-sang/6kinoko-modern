#include "kinoko/actor_manager.h"
#include "kinoko/actor_records.hpp"
#include "kinoko/actor_priority.h"
#include "kinoko/actor_pool.h"
#include "kinoko/actor_pool_dispatch.hpp"
#include "kinoko/actor_owner_list.h"
#include "kinoko/actor_methods.h"
#include "kinoko/animation_storage.h"
#include "kinoko/integer_vector.h"
#include "kinoko/native_buffer.h"
#include <climits>
#include <new>

extern "C" int32_t kinoko_collision_dispatch_all(KinokoActorManager *);
namespace {
using namespace kinoko::actor;
using kinoko::native::RecordView;

bool insert_actor(const ManagerView manager, KinokoActor* actor) {
    auto* entry = kinoko_actor_priority_insert(manager.bytes(&ManagerPrefix::actors), actor);
    if (!entry) return false;
    ActorView(actor).set(&ActorRecord::priority_entry, entry);
    manager.set(&ManagerPrefix::cleanup_pending,uint8_t{1});
    return true;
}
void retire(const ManagerView manager, const ActorView actor) {
    auto *pool=manager.get(&ManagerPrefix::pool);
    pool_methods(pool).retire(pool,nullptr,actor.get(&ActorRecord::pool_handle));
}
}

// 46B0A0. The global host reserves 512 bytes, beyond the verified prefix.
extern "C" KinokoActorManager *kinoko_actor_manager_construct(KinokoActorManager *manager) {
    if (!manager) return nullptr;
    // Clear only the verified host prefix; never overwrite caller tail storage.
    const ManagerView state(manager);
    state.clear();
    auto* animations = state.bytes(&ManagerPrefix::animations);
    KinokoIntegerVector textures{};
    auto* actors = state.bytes(&ManagerPrefix::actors);
    auto layers = state.get(&ManagerPrefix::render_layers);
    const auto rollback = [&]() -> KinokoActorManager* {
        for (auto* layer : layers) delete layer;
        kinoko_priority_destroy(actors);
        kinoko_integer_vector_destroy(&textures);
        kinoko_animation_list_destroy(animations);
        kinoko_animation_lookup_destroy(manager);
        // The base destructor consumes the pool and requires a live owner list.
        if (state.get(&ManagerPrefix::owner_list))
            kinoko_method_actor_owner_delete(manager, nullptr, 0);
        state.clear();
        return nullptr;
    };

    state.set(&ManagerPrefix::methods, kinoko_actor_owner_methods());
    kinoko_actor_owner_list_construct(manager);
    if (!state.get(&ManagerPrefix::owner_list)) return rollback();
    auto* pool = kinoko_actor_pool_create();
    if (!pool) return rollback();
    state.set(&ManagerPrefix::pool, pool);
    kinoko_animation_lookup_construct(manager);
    if (!state.get(&ManagerPrefix::animation_lookup).owner) return rollback();
    kinoko_animation_list_construct(animations);
    if (!state.get(&ManagerPrefix::animations).head) return rollback();
    kinoko_integer_vector_construct(&textures);
    if (!textures.owner) return rollback();
    kinoko_priority_construct(actors);
    if (!state.get(&ManagerPrefix::actors).head) return rollback();
    for (size_t i = 0; i < layers.size(); ++i) {
        layers[i] = new (std::nothrow) RenderLayerRecord{
            kinoko_actor_render_layer_methods(), manager, static_cast<int32_t>(i), 0, 0};
        if (!layers[i]) return rollback();
    }
    state.set(&ManagerPrefix::textures, textures);
    state.set(&ManagerPrefix::render_layers, layers);
    return manager;
}

extern "C" int32_t kinoko_actor_manager_initialize(KinokoActorManager *manager) {
    if (!manager) return 0;
    const ManagerView state(manager);
    state.set(&ManagerPrefix::update_mask,int32_t{-1});
    state.set(&ManagerPrefix::iteration_count,int32_t{0});
    while (kinoko_actor_owner_list_size(manager)<512)
        if (!kinoko_actor_owner_list_acquire(manager)) break;
    kinoko_actor_owner_list_clear(manager);
    return 1;
}

extern "C" KinokoActor *kinoko_actor_manager_create(KinokoActorManager *manager,
    const KinokoOwnedObjectWords *callback,float x,float y,float z,
    const KinokoOwnedObjectWords *argument,const void *initial_data) {
    if (!manager) return nullptr;
    const ManagerView state(manager);
    uint32_t handle{};
    auto *pool=state.get(&ManagerPrefix::pool);
    auto *actor=pool_methods(pool).acquire(pool,nullptr,&handle);
    if (!actor) return nullptr;
    const ActorView view(actor);
    view.set(&ActorRecord::pool_handle,handle);
    view.set(&ActorRecord::owner_references,int32_t{1});
    if (initial_data) kinoko_actor_set_init_data(actor,initial_data);
    if (!kinoko_actor_initialize(actor, manager, callback, x, y, z, argument) ||
        !insert_actor(state, actor)) {
        pool_methods(pool).retire(pool, nullptr, handle);
        return nullptr;
    }
    return actor;
}

extern "C" int32_t kinoko_actor_manager_reindex(KinokoActorManager *manager,KinokoActor *actor) {
    if (!manager || !actor) return 0;
    const ManagerView state(manager);
    const ActorView view(actor);
    auto* entry = view.get(&ActorRecord::priority_entry);
    if (!entry) return insert_actor(state, actor);
    kinoko_actor_priority_reindex(state.bytes(&ManagerPrefix::actors), entry, view.get(&ActorRecord::priority));
    state.set(&ManagerPrefix::cleanup_pending, uint8_t{1});
    return 1;
}

extern "C" void *kinoko_actor_manager_clear_actors(KinokoActorManager *manager) {
    if (!manager) return nullptr;
    const ManagerView state(manager);
    auto* index = state.bytes(&ManagerPrefix::actors);
    for (;;) {
        auto* entry = kinoko_actor_priority_first(index);
        if (entry == state.get(&ManagerPrefix::actors).head) return entry;
        auto* actor = kinoko_actor_priority_value(entry);
        // A release hook can append successors or recursively reset the manager.
        kinoko_actor_priority_erase(index, entry);
        if (!actor) continue;
        const ActorView view(actor);
        view.set(&ActorRecord::priority_entry, static_cast<void*>(nullptr));
        const auto references = view.get(&ActorRecord::owner_references) - 1;
        view.set(&ActorRecord::owner_references, references);
        if (!references) retire(state, view);
    }
}

extern "C" void *kinoko_actor_manager_reset(KinokoActorManager *manager) {
    if (!manager) return nullptr;
    const ManagerView state(manager);
    state.set(&ManagerPrefix::iteration_count,int32_t{0});
    auto *result=kinoko_actor_manager_clear_actors(manager);
    state.set(&ManagerPrefix::cleanup_pending,uint8_t{1});
    return result;
}

namespace {
bool reserve_iteration(const ManagerView& state, int32_t count) {
    // Eight bytes per entry leaves the original growth margin on Win32 and
    // fits one native pointer on x64. Both buffers must cover the same range.
    constexpr int32_t bytes_per_entry = 8;
    if (count <= 0 || count > INT32_MAX / bytes_per_entry) return false;
    const auto required = static_cast<size_t>(count) * sizeof(KinokoActor*);
    for (auto member : {&ManagerPrefix::iteration, &ManagerPrefix::callback_candidates}) {
        const auto buffer = state.get(member);
        const auto begin = reinterpret_cast<uintptr_t>(buffer.begin);
        const auto end = reinterpret_cast<uintptr_t>(buffer.end);
        if (begin && end >= begin && end - begin >= required) continue;
        if (!kinoko_native_buffer_resize(state.bytes(member), count * bytes_per_entry)) return false;
    }
    return true;
}
}

extern "C" int32_t kinoko_actor_manager_refresh(KinokoActorManager* manager) {
    if (!manager) return 0;
    const ManagerView state(manager);
    if (!state.get(&ManagerPrefix::cleanup_pending)) return state.get(&ManagerPrefix::iteration_count);
    auto* index = state.bytes(&ManagerPrefix::actors);
    for (;;) {
        const auto tree = state.get(&ManagerPrefix::actors);
        // Keep the dirty flag and old ranges on an empty or failed refresh.
        state.set(&ManagerPrefix::iteration_count, int32_t{0});
        if (!tree.head || !reserve_iteration(state, tree.count)) return 0;
        int32_t remaining = tree.count;
        state.set(&ManagerPrefix::iteration_count, remaining);
        auto** actors = state.get(&ManagerPrefix::iteration).begin;
        int32_t count = 0, back = 0, middle = 0, front = 0;
        bool changed = false;
        for (auto* entry = kinoko_actor_priority_first(index); entry != tree.head;) {
            auto* actor = kinoko_actor_priority_value(entry);
            const ActorView view(actor);
            // The retirement hook observes both this slot and the pre-release count.
            actors[count] = actor;
            if (view.get(&ActorRecord::release_pending)) {
                view.set(&ActorRecord::priority_entry, static_cast<void*>(nullptr));
                entry = kinoko_actor_priority_erase_next(index, entry);
                const auto revision = priority_revision(index);
                retire(state, view); // Deferred release does not decrement owner references.
                if (state.get(&ManagerPrefix::actors).head != tree.head || priority_revision(index) != revision) {
                    // A hook can insert, reorder or remove even the saved successor.
                    changed = true;
                    break;
                }
                state.set(&ManagerPrefix::iteration_count, --remaining);
                continue;
            }
            ++count;
            const auto priority = view.get(&ActorRecord::priority);
            back += priority == -1;
            middle += priority < 0xffff;
            front += priority < 0x10000;
            entry = kinoko_actor_priority_next(index, entry);
        }
        if (changed) {
            state.set(&ManagerPrefix::cleanup_pending, uint8_t{1});
            continue;
        }
        const int32_t limits[]{0, back, middle, front, count};
        const auto layers = state.get(&ManagerPrefix::render_layers);
        for (size_t i = 0; i < layers.size(); ++i) {
            if (!layers[i]) continue;
            const RecordView<RenderLayerRecord> layer(layers[i]);
            if (i) layer.set(&RenderLayerRecord::begin, limits[i]);
            layer.set(&RenderLayerRecord::end, limits[i + 1]);
        }
        state.set(&ManagerPrefix::cleanup_pending, uint8_t{0});
        return count;
    }
}

extern "C" int32_t kinoko_actor_activate(KinokoActor *actor,KinokoCamera *camera,float extent) {
    if (!actor) return 0;
    const ActorView view(actor);
    if (view.get(&ActorRecord::registration_flag20)) return 0;
    if (camera) {
        const auto a=view.get(&ActorRecord::world_bounds);
        const auto b=RecordView<CameraBoundsRecord>(camera).get(&CameraBoundsRecord::bounds);
        if (!(a.left<=b.right+extent && b.left-extent<=a.right && b.bottom+extent>=a.top && a.bottom>=b.top-extent)) return 0;
    }
    view.set(&ActorRecord::active,uint8_t{1});
    return 1;
}

extern "C" int32_t kinoko_actor_manager_update(KinokoActorManager *manager,KinokoCamera *camera) {
    kinoko_actor_manager_refresh(manager);
    if (!manager) return 0;
    kinoko_collision_dispatch_all(manager);
    kinoko_actor_manager_refresh(manager);
    const ManagerView state(manager);
    auto **actors=state.get(&ManagerPrefix::iteration).begin;
    // 46423D snapshots the buffer, but 464281 reloads the count and 464276
    // reads the mask for each actor. A callback can change the update mask.
    for (int32_t i=0;actors && i<state.get(&ManagerPrefix::iteration_count);++i) {
        auto *actor=actors[i];
        const ActorView view(actor);
        kinoko_actor_manager_trace_actor(1,actor,camera,state.get(&ManagerPrefix::update_mask));
        if (actor && (view.get(&ActorRecord::active) || kinoko_actor_activate(actor,camera,64.0f)) &&
            (view.get(&ActorRecord::update_group)&state.get(&ManagerPrefix::update_mask)))
            kinoko_actor_tick(actor);
        kinoko_actor_manager_trace_actor(2,actor,camera,state.get(&ManagerPrefix::update_mask));
    }
    kinoko_actor_manager_refresh(manager);
    kinoko_actor_manager_refresh_collision();
    actors=state.get(&ManagerPrefix::iteration).begin;
    for (int32_t i=0;actors && i<state.get(&ManagerPrefix::iteration_count);++i) {
        auto *actor=actors[i];
        const ActorView view(actor);
        if (actor && view.get(&ActorRecord::active) &&
            (view.get(&ActorRecord::update_group)&state.get(&ManagerPrefix::update_mask)))
            kinoko_actor_motion_host(actor);
        kinoko_actor_manager_trace_actor(3,actor,camera,state.get(&ManagerPrefix::update_mask));
    }
    return state.get(&ManagerPrefix::iteration_count);
}

extern "C" int32_t kinoko_actor_manager_render_layer(KinokoActorManager *manager,KinokoCamera *camera,int32_t layer_index) {
    if (!manager || layer_index<0) return 0;
    const ManagerView state(manager);
    if (!state.get(&ManagerPrefix::iteration_count)) return 0;
    const auto layers = state.get(&ManagerPrefix::render_layers);
    if (static_cast<size_t>(layer_index) >= layers.size()) return 0;
    auto* layer = layers[layer_index];
    if (!layer) return 0;
    const auto range=RecordView<RenderLayerRecord>(layer).load();
    auto **actors=state.get(&ManagerPrefix::iteration).begin;
    if (!actors || range.begin < 0 || range.end < range.begin ||
        range.end > state.get(&ManagerPrefix::iteration_count)) return 0;
    int32_t result=0;
    for (auto i=range.begin;i<range.end;++i)
        if (actors[i]) result=kinoko_actor_render_host(actors[i],camera);
    return result;
}
