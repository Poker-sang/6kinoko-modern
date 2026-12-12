#include "kinoko/actor_owner_list.h"
#include "kinoko/actor_records.hpp"
#include "kinoko/actor_pool_dispatch.hpp"
#include "kinoko/memory_access.hpp"
#include <cstdlib>
#include <list>
#include <new>

namespace {
using namespace kinoko::actor;
using Owners = std::list<KinokoActor *>;
ManagerView view(KinokoActorManager *manager) { return ManagerView(manager); }
Owners& owners(KinokoActorManager *manager) { return *static_cast<Owners *>(view(manager).get(&ManagerPrefix::owner_list)); }
}

extern "C" void kinoko_actor_owner_list_construct(KinokoActorManager *manager) {
    auto* list = kinoko::memory::allocate_container<Owners>();
    view(manager).set(&ManagerPrefix::owner_list, static_cast<void*>(list));
}
extern "C" uint32_t kinoko_actor_owner_list_size(KinokoActorManager *manager) {
    return static_cast<uint32_t>(owners(manager).size());
}
// 46AA60: get through the pool's virtual entry, install the handle/refcount,
// and append to the owning list in insertion order.
extern "C" KinokoActor *kinoko_actor_owner_list_acquire(KinokoActorManager *manager) {
    if (!manager) return nullptr;
    const auto pool = view(manager).get(&ManagerPrefix::pool);
    if (!pool) return nullptr;
    uint32_t handle = 0;
    auto* actor = pool_methods(pool).acquire(pool, nullptr, &handle);
    if (!actor) return nullptr;
    const ActorView state(actor);
    state.set(&ActorRecord::pool_handle, handle);
    state.set(&ActorRecord::owner_references, int32_t{1});
    try {
        owners(manager).push_back(actor);
    } catch (const std::bad_alloc&) {
        pool_methods(pool).retire(pool, nullptr, handle);
        return nullptr;
    }
    return actor;
}
extern "C" void kinoko_actor_owner_list_clear(KinokoActorManager *manager) {
    if (!manager) return;
    const auto owner = view(manager);
    auto* list = static_cast<Owners*>(owner.get(&ManagerPrefix::owner_list));
    while (list && !list->empty()) {
        // A pool release may recursively drain this list. Each reference must
        // have left the queue before invoking its release hook.
        auto* actor = list->front();
        list->pop_front();
        const ActorView state(actor);
        const auto references = state.get(&ActorRecord::owner_references) - 1;
        state.set(&ActorRecord::owner_references, references);
        if (!references) {
            auto* pool = owner.get(&ManagerPrefix::pool);
            pool_methods(pool).retire(pool, nullptr, state.get(&ActorRecord::pool_handle));
            list = static_cast<Owners*>(owner.get(&ManagerPrefix::owner_list));
        }
    }
}
// 46A9C0/46AAE0: base ownership destruction, not derived animation cleanup.
extern "C" KinokoActorManager* __fastcall kinoko_method_actor_owner_delete(KinokoActorManager* manager, void*, unsigned char flags) {
    view(manager).set(&ManagerPrefix::methods, kinoko_actor_owner_methods());
    kinoko_actor_owner_list_clear(manager);
    const auto pool = view(manager).get(&ManagerPrefix::pool);
    if (pool) pool_methods(pool).destroy(pool,nullptr,1);
    delete &owners(manager);
    view(manager).set(&ManagerPrefix::owner_list,static_cast<void *>(nullptr));
    view(manager).set(&ManagerPrefix::pool,static_cast<KinokoActorPool *>(nullptr));
    if (flags & 1) std::free(manager);
    return manager;
}
