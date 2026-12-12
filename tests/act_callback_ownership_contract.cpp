#include "kinoko/act_layer_storage.hpp"
#include "kinoko/act_host.h"
#include "kinoko/act_runtime.h"
#include "kinoko/act_layer_lifecycle.h"
#include "kinoko/legacy_method_entries.h"
#include "kinoko/actor_lifecycle.h"
#include "kinoko/script_callbacks.h"
#include "kinoko/sqrat_object_bridge.h"
#include "kinoko/squirrel_game_objects.h"
#include "kinoko/squirrel_host_compat.h"
#include "kinoko/squirrel_host_object.hpp"
#include "kinoko/squirrel_source_runtime.h"
#include <squirrel.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>

namespace {
bool expect_missing_root = false;
}

extern "C" {
SQVM* kinoko_primary_vm = nullptr;
SQVM* kinoko_act_vm = nullptr;
const KinokoActHostSymbols* kinoko_act_host_symbols() {
    static const KinokoActHostSymbols symbols{};
    return &symbols;
}
// No script is registered and both lists are empty in this layer fixture.
void kinoko_forget_act_script(void*) {}
void kinoko_destroy_cact_key(void*) { std::abort(); }
// Host ports linked by script_callbacks.cpp; this fixture does not start the game.
int32_t kinoko_actor_user_key_storage[sizeof(KinokoOwnedObjectWords) / sizeof(int32_t)]{};
int32_t kinoko_actor_step_key_storage[sizeof(KinokoOwnedObjectWords) / sizeof(int32_t)]{};
int32_t kinoko_actor_class_storage[sizeof(KinokoOwnedObjectWords) / sizeof(int32_t)]{};
void* kinoko_actor_step_key() { return kinoko_actor_step_key_storage; }
const void* kinoko_actor_vtable() { static const int identity = 0; return &identity; }
void* kinoko_sqplus_root_object() {
    if (!expect_missing_root) std::abort();
    return nullptr;
}
void kinoko_host_free_allocation(int32_t* allocation) { std::free(allocation); }
const void* kinoko_squirrel_object_vtable() { static const int identity = 0; return &identity; }
char kinoko_sqrat_trace_enabled = 0;
const void* kinoko_sqrat_object_vtable() { static const int identity = 0; return &identity; }
const void* kinoko_sqrat_root_vtable() { static const int identity = 0; return &identity; }
void kinoko_trace(const char*) {}
void kinoko_trace_i32(const char*, int32_t) {}
void kinoko_trace_squirrel_name(const char*, int32_t) {}
}

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
class Top final {
public:
    explicit Top(HSQUIRRELVM vm) : vm_(vm), saved_(sq_gettop(vm)) {}
    ~Top() { sq_settop(vm_, saved_); }
    SQInteger saved() const { return saved_; }
private:
    HSQUIRRELVM vm_;
    SQInteger saved_;
};
void top(HSQUIRRELVM vm, SQInteger expected, const char* message) {
    require(sq_gettop(vm) == expected, message);
}
HSQOBJECT empty() { HSQOBJECT value; sq_resetobject(&value); return value; }
SQInteger get_integer(HSQUIRRELVM vm) {
    SQInteger value;
    require(SQ_SUCCEEDED(sq_getinteger(vm, -1, &value)), "read callback count");
    return value;
}
template<class T> void store(void* storage, const T& value) {
    std::memcpy(storage, &value, sizeof(value));
}
template<class T> T load(const void* storage) {
    T value;
    std::memcpy(&value, storage, sizeof(value));
    return value;
}
// Use native-width VM handles and named ACT fields on both x86 and x64.
void callback_ownership(HSQUIRRELVM vm) {
    Top restore(vm);
    HSQOBJECT environment, function;
    sq_newtable(vm); sq_getstackobj(vm,-1,&environment); sq_addref(vm,&environment); sq_pop(vm,1);
    const char* source="return function() { this.calls += 1; };";
    require(SQ_SUCCEEDED(sq_compilebuffer(vm,source,static_cast<SQInteger>(std::strlen(source)),
        "callback-ownership",SQFalse)),"compile callback ownership fixture");
    sq_pushroottable(vm);
    require(SQ_SUCCEEDED(sq_call(vm,1,SQTrue,SQFalse)),"create real script callback");
    sq_getstackobj(vm,-1,&function); sq_addref(vm,&function); sq_pop(vm,2);
    auto set_slot = [&](const char* name, HSQOBJECT value) {
        sq_pushobject(vm,environment); sq_pushstring(vm,name,-1); sq_pushobject(vm,value);
        require(SQ_SUCCEEDED(sq_newslot(vm,-3,SQFalse)),"publish callback fixture slot");
        sq_pop(vm,1);
    };
    HSQOBJECT zero=empty(); zero._type=OT_INTEGER; zero._unVal.nInteger=0;
    set_slot("calls",zero);
    auto has_extra_handle = [&](HSQOBJECT value) {
        sq_pushobject(vm,value);
        const auto last=sq_release(vm,&value);
        sq_addref(vm,&value); sq_pop(vm,1);
        return last==SQFalse;
    };
    // The by-value SqPlus argument is consumed even when the receiver is absent.
    kinoko_primary_vm = vm;
    KinokoScriptCallback missing{};
    expect_missing_root = true;
    require(!kinoko_script_callback_construct(&missing, "Update"), "callback requires a root");
    expect_missing_root = false;
    require(missing.vm == vm && missing.environment.type == OT_NULL && missing.closure.type == OT_NULL,
            "failed construction leaves two releasable empty objects");
    kinoko_destroy_script_callback(&missing);

    KinokoOwnedObjectWords argument{};
    kinoko_sqplus_object_construct_value(&argument, function._type, kinoko::script::data_bits(function));
    require(has_extra_handle(function), "camera argument owns a closure reference");
    kinoko_camera_set_update_callback(nullptr, nullptr, argument);
    require(!has_extra_handle(function), "missing camera releases the incoming closure");
    kinoko_sqplus_object_construct_value(&argument, environment._type, kinoko::script::data_bits(environment));
    require(has_extra_handle(environment), "SetStep argument owns a table reference");
    require(kinoko_actor_set_step_method(nullptr, nullptr, argument) == 0, "missing SetStep receiver is a no-op");
    require(!has_extra_handle(environment), "missing SetStep receiver releases its argument");
    kinoko_primary_vm = nullptr;

    kinoko::act::LayerStorageRecord source_layer{};
    auto* layer = reinterpret_cast<KinokoActLayer*>(&source_layer);
    require(kinoko_act_layer_initialize(layer, nullptr) == layer, "initialize layer without script data");
    auto& object_slot = source_layer.layout_object;
    object_slot.vm = vm;
    store(object_slot.value.data(), environment);
    for (bool owns : {false, true}) {
        object_slot.owns_reference = owns;
        auto* clone = kinoko_method_clone_act_layer(layer, nullptr);
        require(clone != nullptr, "clone layer with a table reference");
        require(has_extra_handle(environment) == owns, "only an owning clone retains the table");
        kinoko_act_layer_clear(clone);
        std::free(clone);
        require(!has_extra_handle(environment), "clearing either clone leaves the source table reference");
    }
    object_slot.owns_reference = 0; // The fixture keeps the original external handle below.
    kinoko_act_layer_clear(layer);

    using Callback=kinoko::act::ActCallbackRecord;
    kinoko::act::LayerObjectRecord object{};
    object.methods=kinoko_sqrat_object_vtable(); object.vm=vm;
    store(object.value.data(),environment);
    int calls=0;
    for (const auto* name : {"Init","Update","OnCreate"}) {
        std::array<unsigned char,sizeof(Callback)+2> storage; storage.fill(0xa7);
        auto* record=storage.data()+1; // Also verify the byte-backed ABI's alignment.
        store(record+offsetof(Callback,vm),vm);
        store(record+offsetof(Callback,environment),empty());
        store(record+offsetof(Callback,closure),empty());
        auto capture = [&] { kinoko_copy_act_callback(vm,storage.data(),1,&object,name); };
        auto execute = [&] {
            kinoko_sqrat_invoke_callback(record);
            sq_pushobject(vm,environment); sq_pushstring(vm,"calls",-1);
            require(SQ_SUCCEEDED(sq_get(vm,-2)),"read callback side effect");
            require(get_integer(vm)==++calls,"restored callback executes in its environment");
            sq_pop(vm,2);
        };
        set_slot(name,function); capture(); execute();
        require(has_extra_handle(environment) && has_extra_handle(function),"active callback owns both references");
        set_slot(name,empty());
        for (int repeat=0;repeat<3;++repeat) {
            capture();
            require(load<HSQOBJECT>(record+offsetof(Callback,environment))._type==OT_NULL &&
                load<HSQOBJECT>(record+offsetof(Callback,closure))._type==OT_NULL,"explicit null clears callback pairs");
            kinoko_release_act_callback(record);
            require(!has_extra_handle(environment) && !has_extra_handle(function),"null callback retains no environment or closure");
        }
        set_slot(name,function); capture(); execute();
        require(has_extra_handle(environment) && has_extra_handle(function),"non-null callback can be restored");
        kinoko_release_act_callback(record); kinoko_release_act_callback(record);
        require(!has_extra_handle(environment) && !has_extra_handle(function),"restored callback releases references once");
        set_slot(name,empty());
        require(storage.front()==0xa7 && storage.back()==0xa7,"callback ownership neighbor canaries");
    }
    require(sq_release(vm,&function)==SQTrue && sq_release(vm,&environment)==SQTrue,"callback fixture owns final external handles");
    top(vm,restore.saved(),"callback ownership balances VM stack");
}
}
int main() {
    try {
        for (int pass = 0; pass < 8; ++pass) {
            std::unique_ptr<SQVM, decltype(&sq_close)> machine(kinoko_sq_open(64), sq_close);
            require(machine != nullptr, "open native-width source VM");
            auto* vm = machine.get();
            callback_ownership(vm);
            auto* child = sq_newthread(vm, 64);
            require(child != nullptr, "open shared-state child VM");
            callback_ownership(child);
            sq_pop(vm, 1);
            top(vm, 0, "callback ownership root/child stack balance");
            std::printf("callback ownership pass %d: root and child VM OK\n", pass + 1);
        }
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
}
