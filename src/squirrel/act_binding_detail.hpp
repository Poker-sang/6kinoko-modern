#pragma once
#include "kinoko/act_host.h"
#include "kinoko/act_script_class.hpp"

int32_t kinoko_publish_chip_resource_class(SQVM* vm, void* root, int32_t* out);

namespace kinoko::act::binding {
inline SQRESULT get_game_integer(SQVM* vm, SQInteger index, int32_t* out) {
    SQInteger value{};
    const auto result = sq_getinteger(vm, index, &value);
    if (SQ_SUCCEEDED(result)) *out = static_cast<int32_t>(value);
    return result;
}

template<class T> T* native_instance_argument(SQVM* vm, int32_t* index = nullptr) {
    void* value = nullptr;
    if (SQ_FAILED(sq_getinstanceup(vm, 1, &value, nullptr)) || !value ||
        (index && SQ_FAILED(get_game_integer(vm, 2, index)))) return nullptr;
    return static_cast<T*>(value);
}

struct LocalScriptObject {
    LayerObjectRecord object;
    explicit LocalScriptObject(SQVM* vm)
        : object{kinoko_act_host_symbols()->sq_object_vtable, vm, {static_cast<int32_t>(OT_NULL)}, 0, {}} {}
    LocalScriptObject(const LocalScriptObject&) = delete;
    LocalScriptObject& operator=(const LocalScriptObject&) = delete;
    ~LocalScriptObject() { kinoko_sqrat_release_pair(object.vm, data()); }
    int32_t* data() noexcept { return object.value.data(); }
};
} // namespace kinoko::act::binding
