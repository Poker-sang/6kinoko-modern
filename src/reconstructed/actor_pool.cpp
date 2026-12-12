#include "kinoko/actor_pool.h"
#include "kinoko/actor_lifecycle.h"
#include "kinoko/memory_access.hpp"
#include "kinoko/method_entry.hpp"
#include "kinoko/actor_records.hpp"
#include <array>
#include <cstdlib>
#include <mutex>
#include <new>
#include <vector>

namespace {
constexpr uint32_t slot_mask = 0xffffu;
constexpr uint32_t no_slot = UINT32_MAX;
struct Slot {
    KinokoActor* actor;
    uint32_t generation;
    uint32_t next_free = no_slot;
};
struct Pool {
    std::recursive_mutex lock;
    std::vector<Slot> slots;
    uint32_t first_free = no_slot;
    uint32_t generation = 0;

    bool contains(uint32_t handle) const noexcept {
        const auto index = handle & slot_mask;
        const auto expected = handle >> 16;
        return expected && index < slots.size() && slots[index].generation == expected;
    }
};
struct PoolHost {
    const void* methods;
    Pool* state;
    std::array<unsigned char, 44> unknown8;
    uint32_t unknown76;
};
static_assert(offsetof(PoolHost, state) == sizeof(void*));
using PoolView = kinoko::native::RecordView<PoolHost>;
PoolView host(KinokoActorPool* manager) { return PoolView(manager); }
Pool& pool(KinokoActorPool* manager) { return *host(manager).get(&PoolHost::state); }
void destroy_actor(KinokoActor *actor, unsigned char flags) {
    auto method = kinoko::method::entry<decltype(&kinoko_actor_delete_method)>(actor, 0);
    method(actor, nullptr, flags);
}
}

extern "C" KinokoActorPool* kinoko_actor_pool_create() {
    kinoko::memory::Allocation<KinokoActorPool> storage(
        static_cast<KinokoActorPool*>(std::calloc(1, sizeof(PoolHost))));
    if (!kinoko_actor_pool_construct(storage.get())) return nullptr;
    return storage.release();
}

extern "C" KinokoActorPool *kinoko_actor_pool_construct(KinokoActorPool *receiver) {
    if (!receiver) return nullptr;
    auto* state = new (std::nothrow) Pool;
    if (!state) return nullptr;
    host(receiver).set(&PoolHost::methods, kinoko_actor_pool_methods());
    host(receiver).set(&PoolHost::state, state);
    return receiver;
}

// Original 46AB10: publish the packed handle before constructing a new Actor;
// reuse the most recently retired slot, updating its generation before reset.
extern "C" KinokoActor *kinoko_actor_pool_acquire(KinokoActorPool *receiver, uint32_t *output) {
    if (!receiver || !output) return nullptr;
    auto& state = pool(receiver);
    std::lock_guard lock(state.lock);
    const bool fresh = state.first_free == no_slot;
    if (fresh && state.slots.size() > slot_mask) return nullptr;
    const auto index = fresh ? static_cast<uint32_t>(state.slots.size()) : state.first_free;
    if (++state.generation > 0xffffu) state.generation = 1;
    *output = index | (state.generation << 16);
    if (!fresh) {
        auto& slot = state.slots[index];
        state.first_free = slot.next_free;
        slot.generation = state.generation;
        return kinoko_actor_construct(slot.actor);
    }

    kinoko::memory::Allocation<KinokoActor> storage(
        static_cast<KinokoActor*>(std::malloc(sizeof(kinoko::actor::ActorRecord))));
    if (!storage) return nullptr;
    auto* actor = kinoko_actor_construct(storage.get());
    if (!actor) return nullptr;
    try {
        state.slots.push_back({actor, state.generation});
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
    return storage.release();
}

extern "C" KinokoActor* __fastcall kinoko_method_lookup_actor(KinokoActorPool* manager, void*, uint32_t handle) {
    if (!manager) return nullptr;
    auto& state = pool(manager);
    std::lock_guard lock(state.lock);
    return state.contains(handle) ? state.slots[handle & slot_mask].actor : nullptr;
}

extern "C" int32_t kinoko_actor_pool_retire(KinokoActorPool *receiver, uint32_t handle) {
    if (!receiver) return 0;
    auto& state = pool(receiver);
    std::lock_guard lock(state.lock);
    if (!state.contains(handle)) return 0;
    const auto index = handle & slot_mask;
    state.slots[index].generation = 0;
    destroy_actor(state.slots[index].actor, 0);
    // Release hooks may grow the vector. Reacquire by index and publish only
    // after destruction, without allocating a separate free-list node.
    state.slots[index].next_free = state.first_free;
    state.first_free = index;
    return 1;
}

extern "C" int32_t __fastcall kinoko_method_actor_pool_count(KinokoActorPool* manager, void*) {
    auto& state = pool(manager);
    std::lock_guard lock(state.lock);
    return static_cast<int32_t>(state.slots.size());
}
extern "C" KinokoActorPool* __fastcall kinoko_method_actor_pool_base_delete(KinokoActorPool* manager, void*, unsigned char flags) {
    host(manager).set(&PoolHost::methods, kinoko_actor_pool_base_methods());
    if (flags & 1) std::free(manager);
    return manager;
}
extern "C" KinokoActorPool* __fastcall kinoko_method_actor_pool_delete(KinokoActorPool* manager, void*, unsigned char flags) {
    auto* state = host(manager).get(&PoolHost::state);
    // Final destruction visits every allocated slot, including recycled ones.
    for (size_t index = 0; index < state->slots.size(); ++index)
        destroy_actor(state->slots[index].actor, 1);
    delete state;
    host(manager).set(&PoolHost::state, static_cast<Pool*>(nullptr));
    return kinoko_method_actor_pool_base_delete(manager, nullptr, flags);
}

extern "C" void kinoko_trace_i32(const char *,int32_t);
extern "C" KinokoActor *kinoko_actor_pool_request(KinokoActorPool *pool,uint32_t *handle) {
    static uint32_t count;
    if (count<3 || (count&63u)==0) kinoko_trace_i32("actor:request",static_cast<int32_t>(count));
    auto *actor=kinoko_actor_pool_acquire(pool,handle);
    if (actor) {
        ++count;
        if (count<=3 || (count&63u)==0) kinoko_trace_i32("actor:created",static_cast<int32_t>(count));
    }
    return actor;
}
