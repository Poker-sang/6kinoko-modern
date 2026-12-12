#include "kinoko/script_diagnostics.hpp"
#include "kinoko/memory_access.hpp"
#include "kinoko/squirrel_native_arguments.h"
#include "kinoko/squirrel_host_compat.h"
#include "kinoko/squirrel_host_object.hpp"

extern "C" void kinoko_trace_i32(const char*, int32_t);

namespace {
using namespace kinoko::script;
bool valid_index(HSQUIRRELVM vm, SQInteger index) noexcept {
    if (!vm || index == 0) return false;
    const auto top = sq_gettop(vm);
    return index > 0 ? index <= top : index >= -top;
}
template<class T, class Getter>
int32_t argument(HSQUIRRELVM vm, SQInteger index, SQObjectType expected,
                 T* output, Getter get) {
    if (!vm) return 0;
    if (!output || !valid_index(vm, index) || sq_gettype(vm, index) != expected) {
        sq_throwerror(vm, "Incorrect function argument");
        return 0;
    }
    T result{};
    if (SQ_FAILED(get(vm, index, &result))) {
        sq_throwerror(vm, "sq_get*() failed (type error)");
        return 0;
    }
    kinoko::memory::store(output, result);
    return 1;
}
} // namespace

extern "C" void* kinoko_native_target_from_userdata(SQVM* vm) {
    static int trace_count;
    if (!vm) return nullptr;
    const auto top = sq_gettop(vm);
    if (top <= 0) return nullptr;
    // CallNative appends the captured userdata AFTER all user arguments.
    // Initialize before querying: failed conversion does not write the output.
    SQUserPointer payload = nullptr;
    const auto status = sq_getuserdata(vm, -1, &payload, nullptr);
    const bool readable = SQ_SUCCEEDED(status) && payload &&
        sq_getsize(vm, -1) >= static_cast<SQInteger>(sizeof(void*));
    auto* target = readable ? kinoko::memory::load<void*>(payload) : nullptr;
    if (trace_count < 96) {
        kinoko_trace_i32("native-userdata:vm", diagnostic_address(vm));
        kinoko_trace_i32("native-userdata:top", static_cast<int32_t>(top));
        kinoko_trace_i32("native-userdata:lookup", static_cast<int32_t>(status));
        kinoko_trace_i32("native-userdata:payload", diagnostic_address(payload));
        const auto bits = static_cast<uint32_t>(diagnostic_address(payload));
        if (readable && bits >= 0x10000u && bits < 0x7f000000u)
            kinoko_trace_i32("native-userdata:value", diagnostic_address(target));
        ++trace_count;
    }
    return target;
}
extern "C" void* kinoko_native_callback_from_stack(SQVM* vm) {
    if (!vm || sq_gettop(vm) <= 0) return nullptr;
    SQUserPointer payload = nullptr, tag = nullptr;
    if (SQ_FAILED(sq_getuserdata(vm, -1, &payload, &tag)) || tag || !payload ||
        sq_getsize(vm, -1) < static_cast<SQInteger>(sizeof(void*)))
        return nullptr;
    return kinoko::memory::load<void*>(payload);
}
extern "C" int32_t kinoko_native_string_arg(SQVM* vm, int32_t index, const char** output) {
    static int trace_count;
    if (trace_count < 64) {
        kinoko_trace_i32("native-string-arg:vm", diagnostic_address(vm));
        kinoko_trace_i32("native-string-arg:index", index);
        kinoko_trace_i32("native-string-arg:type", valid_index(vm, index) ? sq_gettype(vm, index) : OT_NULL);
        ++trace_count;
    }
    return argument(vm, index, OT_STRING, output, sq_getstring);
}
extern "C" int32_t kinoko_native_integer_arg(SQVM* vm, int32_t index, int32_t* output) {
    SQInteger value = 0;
    const auto result = argument(vm, index, OT_INTEGER,
                                 output ? &value : nullptr, sq_getinteger);
    if (result) kinoko::memory::store(output, static_cast<int32_t>(value));
    return result;
}
extern "C" int32_t kinoko_native_float_arg(SQVM* vm, int32_t index, float* output) {
    static_assert(sizeof(SQFloat) == sizeof(float));
    return argument(vm, index, OT_FLOAT, output, sq_getfloat);
}
extern "C" int32_t kinoko_native_value_pair(SQVM* vm, int32_t index, int32_t* output) {
    // sq_getstackobj does NOT validate indices in Squirrel 2.2.2.
    if (!output || !vm || index < 1 || index > sq_gettop(vm)) return 0;
    HSQOBJECT value;
    sq_getstackobj(vm, index, &value);
    kinoko::memory::store(output, value);
    return 1;
}
extern "C" int32_t kinoko_squirrel_pair_from_stack(SQVM* vm, int32_t index, int32_t* output) {
    if (!output || !vm || index < 1 || index > sq_gettop(vm)) return 0;
    ObjectView destination(output);
    destination.initialize(kinoko_squirrel_object_vtable());
    destination.capture(vm, index);
    return 1;
}
