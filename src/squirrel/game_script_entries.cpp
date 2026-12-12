#include "kinoko/game_script_api.h"
#include "kinoko/squirrel_host_object.hpp"
#include "kinoko/squirrel_local_object.hpp"
#include "kinoko/squirrel_native_arguments.h"
#include "kinoko/squirrel_game_objects.h"

extern "C" void kinoko_trace_i32(const char*, int32_t);

namespace {
using namespace kinoko::script;

KinokoOwnedObjectWords transfer(HSQUIRRELVM vm, HSQOBJECT value) {
    sq_addref(vm, &value);
    return {kinoko_squirrel_object_vtable(), static_cast<int32_t>(value._type), data_bits(value)};
}
bool read(HSQUIRRELVM vm, int index, HSQOBJECT& result) {
    return vm && index > 0 && index <= sq_gettop(vm) && SQ_SUCCEEDED(sq_getstackobj(vm, index, &result));
}
}

extern "C" intptr_t kinoko_script_global_update_entry(SQVM* vm) {
    const auto target = reinterpret_cast<decltype(&kinoko_script_set_global_update)>(kinoko_native_target_from_userdata(vm));
    HSQOBJECT environment{}, closure{};
    if (!target || !read(vm, 3, environment) || !read(vm, 2, closure)) return 0;
    // Acquire the environment first, then pass the closure as the first argument.
    const auto env = transfer(vm, environment);
    const auto fn = transfer(vm, closure);
    target(fn, env);
    return 0;
}

extern "C" intptr_t kinoko_script_create_actor_entry(SQVM* vm) {
    const auto target = reinterpret_cast<decltype(&kinoko_script_create_actor)>(kinoko_native_target_from_userdata(vm));
    const auto top = vm ? sq_gettop(vm) : 0;
    kinoko_trace_i32("native-471df0:top", static_cast<int32_t>(top));
    constexpr const char* labels[] = {
        "native-471df0:type2", "native-471df0:type3", "native-471df0:type4", "native-471df0:type5"
    };
    for (int i = 2; i <= 5; ++i) {
        kinoko_trace_i32(labels[i - 2], i <= top ? sq_gettype(vm, i) : OT_NULL);
    }
    HSQOBJECT closure{}, argument{};
    float x{}, y{}, z{};
    if (!target || top < 6 || !read(vm, 2, closure) ||
        !kinoko_native_float_arg(vm, 3, &x) || !kinoko_native_float_arg(vm, 4, &y) ||
        !kinoko_native_float_arg(vm, 5, &z) || !read(vm, 6, argument)) return 0;

    LocalObject result;
    const auto arg = transfer(vm, argument);
    const auto fn = transfer(vm, closure);
    target(result.data(), fn, x, y, z, arg);
    kinoko_push_script_object(vm, result.data());
    return 1;
}
