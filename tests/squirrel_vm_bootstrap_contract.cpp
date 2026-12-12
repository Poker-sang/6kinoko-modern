#include "allocation_failure.hpp"
#include "kinoko/squirrel_host_object.hpp"
#include "kinoko/squirrel_source_runtime.h"
#include "kinoko/squirrel_vm_bootstrap.h"
#include <cstdio>
#include <cstdlib>

namespace {
int opens = 0;
int releases = 0;
bool fail_open = false;

void require(bool ok, const char* message) {
    if (ok) return;
    std::fprintf(stderr, "VM bootstrap: %s\n", message);
    std::abort();
}

void* check_root(SQVM* vm) {
    const auto top = sq_gettop(vm);
    auto* cached = kinoko_sqplus_root_object();
    require(cached && kinoko_sqplus_root_object() == cached, "repeat lookup reuses the wrapper");
    require(sq_gettop(vm) == top, "root lookup balances the stack");
    const auto value = kinoko::script::ObjectView(cached).value();
    sq_pushroottable(vm);
    HSQOBJECT root{};
    sq_getstackobj(vm, -1, &root);
    sq_pop(vm, 1);
    require(value._type == OT_TABLE && kinoko::script::data_bits(value) == kinoko::script::data_bits(root),
            "cached table belongs to the selected VM");
    return cached;
}
}

extern "C" {
SQVM* kinoko_primary_vm = nullptr;
SQVM* kinoko_script_open_primary_vm(int32_t stack_size) {
    ++opens;
    return fail_open ? nullptr : kinoko_sq_open(stack_size);
}
void kinoko_script_release_owned_state(SQVM* root, SQSharedState* shared) {
    require(root && kinoko_sq_shared_state(root) == shared, "matching root and shared state");
    require(kinoko_sq_shared_state(kinoko_primary_vm) != shared, "detach wrappers before deleting the VM");
    ++releases;
    kinoko_sq_delete_shared_state(shared);
}
const void* kinoko_squirrel_object_vtable() { static const int identity = 0; return &identity; }
void kinoko_host_free_allocation(int32_t* pointer) { std::free(pointer); }
void kinoko_trace(const char*) {}
void kinoko_trace_i32(const char*, int32_t) {}
void kinoko_trace_squirrel_name(const char*, int32_t) {}
}

int main() {
    fail_open = true;
    require(!kinoko_sqplus_select_vm(nullptr) && opens == 1, "failed host open");
    fail_open = false;
    kinoko::test::allocations_before_failure = 0;
    require(!kinoko_sqplus_select_vm(nullptr) && opens == 1, "failed bookkeeping cannot publish a VM");
    require(!kinoko_primary_vm && !kinoko_sqplus_root_object(), "failed selection leaves no root");
    kinoko_sq_release_owned_states();
    require(!releases, "neither failed open created an owner");

    require(kinoko_sqplus_select_vm(nullptr), "open owned VM");
    check_root(kinoko_primary_vm);
    auto* borrowed = kinoko_sq_open(64);
    require(borrowed && kinoko_sqplus_select_vm(borrowed), "switch to borrowed VM");
    sq_pushinteger(borrowed, 41);
    auto* root = check_root(borrowed);
    kinoko_sq_release_owned_states();
    require(releases == 1 && kinoko_primary_vm == borrowed && check_root(borrowed) == root,
            "release retains the unrelated borrowed VM");
    kinoko_sqplus_release_vm_wrappers();
    require(sq_gettop(borrowed) == 1, "borrowed VM remains usable");
    sq_close(borrowed);

    require(kinoko_sqplus_select_vm(nullptr), "reopen after cleanup");
    auto* child = sq_newthread(kinoko_primary_vm, 64);
    require(child && kinoko_sqplus_select_vm(child), "select child of an owned VM");
    check_root(child);
    kinoko_sq_release_owned_states();
    kinoko_sq_release_owned_states();
    require(releases == 2 && !kinoko_primary_vm && !kinoko_sqplus_root_object(),
            "shared child detaches and repeated cleanup releases nothing");
}
