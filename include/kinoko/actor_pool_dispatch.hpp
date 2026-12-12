#pragma once
#include "kinoko/actor_pool.h"
#include "kinoko/memory_access.hpp"
#include "kinoko/method_entry.hpp"

namespace kinoko::actor {
// Preserve the original virtual interface, including ABI fixture pools.
struct PoolMethods {
    decltype(&kinoko_method_actor_pool_delete) destroy;
    KinokoActor *(KINOKO_METHOD_ENTRY *acquire)(KinokoActorPool *,void*,uint32_t *);
    int32_t (KINOKO_METHOD_ENTRY *retire)(KinokoActorPool *,void*,uint32_t);
};
static_assert(sizeof(PoolMethods) == 3 * sizeof(void*));
inline PoolMethods pool_methods(const KinokoActorPool* pool) {
    const auto* table = memory::load<const void*>(pool);
    return memory::load<PoolMethods>(table);
}
}
