#include "kinoko/squirrel_value_bridge.h"
#include "kinoko/squirrel_vm_lifecycle.h"
#include "kinoko/squirrel_source_runtime.h"

#include <cstddef>

#include "sqpcheader.h"
#include "sqvm.h"
#include "sqclosure.h"
#include "sqfuncproto.h"

namespace {
int32_t address(const void *p) {
    return static_cast<int32_t>(reinterpret_cast<uintptr_t>(p));
}
#if INTPTR_MAX == INT32_MAX
static_assert(sizeof(void *) == 4);
static_assert(sizeof(SQVM) == 168);
static_assert(offsetof(SQVM, _sharedstate) == 140);
static_assert(offsetof(SQVM, _suspended) == 148);
static_assert(offsetof(SQVM, _suspended_root) == 152);
static_assert(offsetof(SQVM, _suspended_target) == 156);
static_assert(offsetof(SQVM, _suspended_traps) == 160);
static_assert(offsetof(SQVM, _suspend_varargs) == 164);
#endif
}

// 490C40 / SQVM::Suspend, with the original explicit VM receiver.
extern "C" int32_t kinoko_sq_suspend(SQVM* vm) {
    return vm->Suspend();
}

// 48ADB0 / sq_wakeupvm: source ownership and API ordering, current interpreter.
extern "C" int32_t kinoko_sq_wakeup(SQVM* vm, int32_t wakeupret,
                                      int32_t retval, int32_t raiseerror) {
    return sq_wakeupvm(vm, wakeupret != 0, retval != 0, raiseerror != 0);
}

// 4A2C80 / thread_call. A local owner keeps the child alive across stack moves.
extern "C" int32_t kinoko_sq_thread_call(SQVM* vm) {
    auto *v = vm;
    SQObjectPtr object = stack_get(v, 1);
    if (sq_type(object) != OT_THREAD) return sq_throwerror(v, _SC("wrong parameter"));
    auto *thread = _thread(object);
    const auto nargs = sq_gettop(v);
    // Match the active source delegate: reserve the root and all arguments
    // before copying into the child's independently sized stack.
    sq_reservestack(thread, nargs);
    thread->Push(thread->_roottable);
    for (SQInteger i = 2; i <= nargs; ++i) sq_move(thread, v, i);
    if (SQ_SUCCEEDED(kinoko_sq_call(thread, nargs, SQTrue, SQFalse))) {
        sq_move(v, thread, -1);
        sq_pop(thread, 1);
        return 1;
    }
    v->_lasterror = thread->_lasterror;
    return SQ_ERROR;
}

// 4A2DF0 / thread_wakeup. In particular, 4A2F23 assigns to the PARENT error.
extern "C" int32_t kinoko_sq_thread_wakeup(SQVM* vm) {
    auto *v = vm;
    SQObjectPtr object = stack_get(v, 1);
    if (sq_type(object) != OT_THREAD) return sq_throwerror(v, _SC("wrong parameter"));
    auto *thread = _thread(object);
    const auto state = sq_getvmstate(thread);
    if (state == SQ_VMSTATE_IDLE)
        return sq_throwerror(v, _SC("cannot wakeup a idle thread"));
    if (state == SQ_VMSTATE_RUNNING)
        return sq_throwerror(v, _SC("cannot wakeup a running thread"));
    const SQBool wakeupret = sq_gettop(v) > 1;
    if (wakeupret) sq_move(thread, v, 2);
    if (SQ_SUCCEEDED(kinoko_sq_wakeup(thread, wakeupret, SQTrue, SQFalse))) {
        sq_move(v, thread, -1);
        sq_pop(thread, 1);
        if (sq_getvmstate(thread) == SQ_VMSTATE_IDLE) sq_settop(thread, 1);
        return 1;
    }
    sq_settop(thread, 1);
    v->_lasterror = thread->_lasterror;
    return SQ_ERROR;
}

extern "C" int32_t kinoko_sq_thread_status(SQVM* vm) {
    auto *v = vm;
    switch (sq_getvmstate(_thread(stack_get(v, 1)))) {
    case SQ_VMSTATE_IDLE: sq_pushstring(v, _SC("idle"), -1); break;
    case SQ_VMSTATE_RUNNING: sq_pushstring(v, _SC("running"), -1); break;
    case SQ_VMSTATE_SUSPENDED: sq_pushstring(v, _SC("suspended"), -1); break;
    }
    return 1;
}

extern "C" int32_t kinoko_sq_newthread(SQVM* vm) {
    auto *v = vm;
    const auto size = (_funcproto(_closure(stack_get(v, 2))->_function)->_stacksize << 1) + 2;
    auto *child = kinoko_sq_create_thread(vm, size > 12 ? size : 12);
    if (!child) return SQ_ERROR;
    sq_move(child, v, -2);
    return 1;
}
