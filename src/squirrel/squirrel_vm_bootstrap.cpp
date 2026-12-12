#include <squirrel.h>
#include <sqstdaux.h>
#include <sqstdio.h>
#include <sqstdblob.h>
#include <sqstdmath.h>
#include <sqstdstring.h>
#include "kinoko/squirrel_vm_bootstrap.h"
#include "kinoko/squirrel_host_compat.h"
#include "kinoko/squirrel_host_object.hpp"
#include "kinoko/squirrel_legacy_api.h"
#include "kinoko/squirrel_source_runtime.h"
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <forward_list>
#include <new>

extern "C" { extern SQVM* kinoko_primary_vm; }
namespace {
kinoko::script::ObjectStorage cached_root{};
kinoko::script::ObjectStorage thread_wrapper{};

struct OwnedState {
    SQVM* root;
    SQSharedState* shared;
};
std::forward_list<OwnedState>& owned_states() {
    static std::forward_list<OwnedState> values;
    return values;
}

SQVM* open_owned_vm() {
    auto& states = owned_states();
    static const int registered = std::atexit(kinoko_sq_release_owned_states);
    if (registered != 0) return nullptr;
    // The host publishes a fallback VM during open. Secure its cleanup
    // record before that call.
    try {
        states.emplace_front();
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
    auto* vm = kinoko_script_open_primary_vm(1024);
    if (!vm) {
        states.pop_front();
        return nullptr;
    }
    states.front() = {vm, kinoko_sq_shared_state(vm)};
    return vm;
}
}
extern "C" void kinoko_sq_release_owned_states(void) {
    // A selected child can share an owned state. Leave unrelated borrowed
    // machines and their wrappers alone.
    std::forward_list<OwnedState> pending;
    pending.splice_after(pending.before_begin(), owned_states());
    for (const auto& state : pending) {
        if (kinoko_sq_shared_state(kinoko_primary_vm) == state.shared)
            kinoko_sqplus_release_vm_wrappers();
        kinoko_script_release_owned_state(state.root, state.shared);
    }
}
extern "C" int32_t kinoko_sqplus_release_vm_wrappers(void) {
    // Both external references belong to the outgoing VM.
    if (cached_root.value._type == OT_TABLE) kinoko_sqplus_object_destroy(&cached_root);
    kinoko_sqplus_object_reset(&thread_wrapper);
    kinoko_primary_vm = nullptr;
    return 0;
}
extern "C" void kinoko_sqplus_print(SQVM*, const char* format, ...) {
    char message[4096]{};
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(message, sizeof(message), format ? format : "", arguments);
    va_end(arguments);
    std::puts(message);
}
extern "C" void* kinoko_sqplus_root_object(void) {
    auto* vm = kinoko_primary_vm;
    if (!vm) return nullptr;
    if (cached_root.value._type == OT_TABLE) return &cached_root;
    kinoko_sqplus_object_initialize(&cached_root);
    kinoko::script::StackTop stack(vm);
    sq_pushroottable(vm);
    if (kinoko_sqplus_object_capture(&cached_root, -1) != OT_TABLE) {
        kinoko_sqplus_object_destroy(&cached_root);
        return nullptr;
    }
    return &cached_root;
}
extern "C" int32_t kinoko_sqplus_select_vm(SQVM* current) {
    if (current && kinoko_primary_vm == current) return 1;
    kinoko_sqplus_release_vm_wrappers();
    if (!current) {
        current = open_owned_vm();
        if (!current) return 0;
        sq_setprintfunc(current, kinoko_sqplus_print);
        sq_pushroottable(current);
        sqstd_register_iolib(current);
        sqstd_register_bloblib(current);
        sqstd_register_mathlib(current);
        sqstd_register_stringlib(current);
        sqstd_seterrorhandlers(current);
        kinoko_sq_pop(current, 1);
    }
    kinoko_primary_vm = current;
    kinoko_sqplus_object_assign_thread(&thread_wrapper, current);
    return 1;
}
