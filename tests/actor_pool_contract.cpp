#include "kinoko/actor_pool.h"
#include "kinoko/actor_lifecycle.h"
#include "kinoko/memory_access.hpp"
#include <cstdio>
#include <cstdlib>

namespace {
#define CHECK(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "actor pool line %d: %s\n", __LINE__, #condition); std::abort(); \
} } while (0)

KinokoActorPool* pool;
KinokoActor* nested;
uint32_t retiring_handle, nested_handle;
unsigned retired, freed;

KinokoActor* __fastcall destroy(KinokoActor* actor, void*, unsigned char flags) {
    if (flags & 1) {
        ++freed;
        std::free(actor);
        return nullptr;
    }
    ++retired;
    if (retiring_handle) {
        CHECK(!kinoko_method_lookup_actor(pool, nullptr, retiring_handle));
        CHECK(!kinoko_actor_pool_retire(pool, retiring_handle));
        nested = kinoko_actor_pool_acquire(pool, &nested_handle);
        CHECK(nested && nested != actor);
    }
    return actor;
}
}

extern "C" {
const void* kinoko_actor_pool_methods() { return nullptr; }
const void* kinoko_actor_pool_base_methods() { return nullptr; }
void kinoko_trace_i32(const char*, int32_t) {}
KinokoActor* kinoko_actor_construct(KinokoActor* actor) {
    static decltype(&kinoko_actor_delete_method) methods[]{destroy};
    kinoko::memory::store(actor, &methods[0]);
    return actor;
}
}

int main() {
    pool = kinoko_actor_pool_create();
    CHECK(pool);
    uint32_t first = 0;
    auto* original = kinoko_actor_pool_acquire(pool, &first);
    CHECK(original && first == 0x10000);
    CHECK(kinoko_method_lookup_actor(pool, nullptr, first) == original);
    retiring_handle = first;
    CHECK(kinoko_actor_pool_retire(pool, first));
    retiring_handle = 0;
    CHECK(!kinoko_method_lookup_actor(pool, nullptr, 0));
    CHECK(!kinoko_actor_pool_retire(pool, 0) && !kinoko_actor_pool_retire(pool, first));
    CHECK(retired == 1 && kinoko_method_lookup_actor(pool, nullptr, nested_handle) == nested);

    CHECK(kinoko_actor_pool_retire(pool, nested_handle));
    uint32_t a, b;
    CHECK(kinoko_actor_pool_acquire(pool, &a) == nested);
    CHECK(kinoko_actor_pool_acquire(pool, &b) == original);
    CHECK(a != nested_handle && b != first && !kinoko_method_lookup_actor(pool, nullptr, first));

    // The slot and generation each occupy 16 bits. A full pool can still reuse a retired slot.
    uint32_t last = 0;
    for (uint32_t i = 2; i <= 0xffff; ++i) {
        CHECK(kinoko_actor_pool_acquire(pool, &last));
        CHECK((last & 0xffff) == i && (last >> 16) != 0);
    }
    uint32_t overflow = 0;
    CHECK(!kinoko_actor_pool_acquire(pool, &overflow));
    CHECK(kinoko_method_actor_pool_count(pool, nullptr) == 0x10000);
    CHECK(kinoko_actor_pool_retire(pool, last));
    CHECK(kinoko_actor_pool_acquire(pool, &overflow) && (overflow & 0xffff) == 0xffff);
    CHECK(kinoko_method_lookup_actor(pool, nullptr, b) == original);
    kinoko_method_actor_pool_delete(pool, nullptr, 1);
    CHECK(freed == 0x10000 && retired == 3);
}
