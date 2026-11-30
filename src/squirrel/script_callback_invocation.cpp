#include "kinoko/script_callbacks.h"
#include "kinoko/native_record_view.hpp"
#include "kinoko/squirrel_binding_detail.hpp"
#include "kinoko/squirrel_source_runtime.h"
extern "C" void kinoko_trace_i32(const char *,int32_t);
namespace {
using namespace kinoko::script;
using namespace kinoko::script::binding;
using CallbackView=kinoko::native::RecordView<KinokoScriptCallback>;
struct CallbackArgument {
    KinokoOwnedObjectWords* value;
    ~CallbackArgument() { kinoko_sqplus_object_destroy(value); }
};
}
// Shared invocation has no dependency on the game Actor class or bootstrap.
extern "C" int32_t kinoko_script_callback_invoke(KinokoScriptCallback *callback) {
    if (!callback) return -1;
    const CallbackView view(callback);
    auto *vm=view.get(&KinokoScriptCallback::vm);
    if (!vm) return -1;
    const auto base=sq_gettop(vm);
    ObjectView(view.bytes(&KinokoScriptCallback::closure)).push(vm);
    ObjectView(view.bytes(&KinokoScriptCallback::environment)).push(vm);
    const auto result=kinoko_sq_call(vm, 1, 1, 1);
    if (result<0) {
        kinoko_trace_i32("actor:step-call-failed",result);
        sq_settop(vm,base);
        return result;
    }
    // Pop returns the VM identity, not a call status. Its low 32 bits can
    // be negative on x64; returning them clears a successful update callback.
    kinoko_sq_pop(vm, 2);
    return result;
}
extern "C" int32_t kinoko_script_callback_invoke_owned(KinokoScriptCallback *callback,KinokoOwnedObjectWords *argument,int32_t type,intptr_t data) {
    if (!argument) return -1;
    CallbackArgument owner{argument};
    if (!callback) return -1;
    const CallbackView view(callback);
    auto *vm=view.get(&KinokoScriptCallback::vm);
    if (!vm) return -1;
    ObjectView(view.bytes(&KinokoScriptCallback::closure)).push(vm);
    ObjectView(view.bytes(&KinokoScriptCallback::environment)).push(vm);
    sq_pushobject(vm,borrowed_value(type,data));
    const auto result=kinoko_sq_call(vm, 2, SQTrue, SQTrue);
    if (SQ_SUCCEEDED(result)) sq_pop(vm,2);
    return result;
}
