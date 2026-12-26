#include "kinoko/squirrel_native_calls.h"
#include "kinoko/audio_runtime.h"
#include "kinoko/act_types.h"
#include "squirrel_bridge_test_support.hpp"
#include <climits>
#include <type_traits>

extern "C" {
char kinoko_sqrat_trace_enabled = 0;
const void* kinoko_squirrel_object_vtable(void) { static const int tag = 1; return &tag; }
void kinoko_trace_i32(const char*, int32_t) {}
}
namespace {
using namespace bridge_test;
using kinoko::script::ObjectStorage;
using kinoko::script::borrowed_value;
int native_calls = 0, consumed = 0, released = 0, property_value = 0;
HSQUIRRELVM active_vm = nullptr;
struct Native { int32_t marker = 31337; int32_t value = 0; };
Native native;

int32_t __cdecl set_name(void* self, const char* value) {
    require(self == &native && std::string(value) == "name", "explicit cdecl receiver/string");
    require(receiver == active_vm, "cdecl callback active VM receiver");
    ++native_calls; return 98;
}
int32_t __cdecl set_three(void* self, int32_t a, int32_t b, int32_t c) {
    require(self == &native && a == -3 && b == 17 && c == 29, "cdecl argument order");
    ++native_calls; return 97;
}
int32_t __cdecl two(void* self, int32_t a, int32_t b) {
    require(self == &native && a == 19 && b == 7, "cdecl two arguments");
    ++native_calls; return 0x100; // Boolean is full-word !=0, not low-byte truth.
}
void __fastcall zero_method(Native* self, void*) { require(self == &native, "zero thiscall ECX"); ++self->value; }
void __fastcall one_method(Native* self, void*, int32_t value) {
    require(self == &native, "one thiscall ECX"); self->value = value;
}
int32_t __fastcall draw_method(Native* self, void*, int32_t x, int32_t y,
    int32_t w, int32_t h, KinokoActResource* resource, int32_t sx, int32_t sy, int32_t blend, float alpha) {
    require(self == &native && x == -2 && y == 3 && w == 4 && h == 5, "draw dimensions and receiver");
    require(resource == reinterpret_cast<KinokoActResource*>(&native) && sx == 6 && sy == 7 && blend == 8, "draw resource and flags");
    require(alpha == 0.375f, "draw floating point argument bits");
    ++native_calls; return 1234;
}
SQInteger release_userdata(SQUserPointer, SQInteger) { ++released; return 0; }
void consume(KinokoOwnedObjectWords object) {
    require(object.vtable == kinoko_squirrel_object_vtable(), "by-value vtable");
    require(object.type == OT_USERDATA, "by-value object tag");
    auto value = borrowed_value(object.type, object.value);
    // A single external handle was transferred to this native callee. No caller
    // destructor may consume it a second time; stack ownership is independent.
    require(sq_release(active_vm, &value) == SQTrue, "callee consumes transferred last external handle");
    ++consumed;
}
int32_t __cdecl pair_id(int32_t id, KinokoOwnedObjectWords closure, KinokoOwnedObjectWords environment) {
    require(id == 42, "callback integer id"); consume(closure); consume(environment); return 0;
}
int32_t __cdecl pair_name(const char* text, KinokoOwnedObjectWords closure, KinokoOwnedObjectWords environment) {
    require(std::string(text) == "pair", "callback name");
    consume(closure); consume(environment); return 0;
}
int32_t __cdecl one_name(const char* text, KinokoOwnedObjectWords environment) {
    require(std::string(text) == "one", "one-object callback name"); consume(environment); return 0;
}
int32_t __cdecl constant() { ++native_calls; return -971; }
void __cdecl optional_name(const char* name) { require(std::string(name) == "optional", "optional string"); ++native_calls; }
int32_t __cdecl optional_two(int32_t a, int32_t b) {
    require(a == -5 && b == 13, "optional two integer order");
    ++native_calls;
    return 17;
}
int32_t __cdecl bool_name(const char* text) {
    require(std::string(text) == "loaded", "single string callback value");
    ++native_calls; return 0x100;
}
int32_t __cdecl string_object(const char* text, ObjectStorage object) {
    require(std::string(text) == "table", "string/object callback value");
    require(object.vtable == kinoko_squirrel_object_vtable(), "string/object wrapper vtable");
    require(sq_release(active_vm, &object.value) == SQTrue, "string/object callee consumes external handle");
    ++consumed; return 1;
}
int32_t __cdecl play_four(const char* text, int32_t a, int32_t b, int32_t truth) {
    require(std::string(text) == "bgm" && a == 2 && b == 3 && truth == 1, "four argument callback");
    ++native_calls;
    return 31;
}
int32_t __cdecl play_five(const char* text, int32_t a, int32_t b, int32_t c, int32_t truth) {
    require(std::string(text) == "se" && a == 4 && b == 5 && c == 6 && truth == 0, "five argument callback");
    ++native_calls;
    return 47;
}
static_assert(std::is_same_v<decltype(&optional_two), decltype(&kinoko_audio_fade_bgm)>);
static_assert(std::is_same_v<decltype(&play_four), decltype(&kinoko_audio_play_bgm)>);
static_assert(std::is_same_v<decltype(&play_five), decltype(&kinoko_audio_play_bgm_margin)>);
int32_t __cdecl integer_callback(int32_t value) { require(value == -44, "integer callback"); ++native_calls; return 0; }
int32_t __cdecl float_callback(float a, float b) { require(a == 1.5f && b == -2.25f, "float callback"); ++native_calls; return 0; }

void captured_closure(HSQUIRRELVM vm, SQFUNCTION fn, void* target,
    SQInteger size = sizeof(void*), bool tagged = false) {
    void* payload = sq_newuserdata(vm, size);
    if (size >= static_cast<SQInteger>(sizeof(target))) std::memcpy(payload, &target, sizeof(target));
    if (tagged) require(SQ_SUCCEEDED(sq_settypetag(vm, -1, &native)), "set capture typetag");
    sq_newclosure(vm, fn, 1);
}
void register_method(HSQUIRRELVM vm, const char* name, SQFUNCTION fn, void* target,
    bool tagged = false) {
    sq_pushstring(vm, name, -1); captured_closure(vm, fn, target, sizeof(void*), tagged);
    require(SQ_SUCCEEDED(sq_newslot(vm, -3, SQFalse)), "register native method");
}
void register_root(HSQUIRRELVM vm, const char* name, SQFUNCTION fn, void* target) {
    Top restore(vm); sq_pushroottable(vm); register_method(vm, name, fn, target);
}
void push_instance(HSQUIRRELVM vm) {
    require(SQ_SUCCEEDED(sq_newclass(vm, SQFalse)), "new source class");
    require(SQ_SUCCEEDED(sq_createinstance(vm, -1)), "new source instance");
    sq_remove(vm, -2); require(SQ_SUCCEEDED(sq_setinstanceup(vm, -1, &native)), "native receiver");
}
void methods(HSQUIRRELVM vm) {
    Top restore(vm);
    const auto before = native_calls;
    sq_pushroottable(vm); sq_pushstring(vm, "Host", -1); sq_newclass(vm, SQFalse);
    register_method(vm,"name",kinoko_input_save_entry,reinterpret_cast<void*>(set_name));
    register_method(vm,"three",kinoko_input_assign_entry,reinterpret_cast<void*>(set_three));
    register_method(vm,"truth",kinoko_input_wait_entry,reinterpret_cast<void*>(two));
    register_method(vm,"number",kinoko_input_get_entry,reinterpret_cast<void*>(two));
    register_method(vm,"zero",kinoko_native_nullary_member_callback,reinterpret_cast<void*>(zero_method),true);
    register_method(vm,"one",kinoko_native_integer_member_callback,reinterpret_cast<void*>(one_method),true);
    register_method(vm,"draw",kinoko_native_draw_member_callback,reinterpret_cast<void*>(draw_method),true);
    sq_pushstring(vm,"weakref",-1); sq_newclosure(vm,kinoko_native_class_weakref_callback,0); sq_newslot(vm,-3,SQFalse);
    require(SQ_SUCCEEDED(sq_newslot(vm,-3,SQFalse)),"publish class");
    sq_pushstring(vm,"host",-1);
    sq_pushstring(vm,"Host",-1); require(SQ_SUCCEEDED(sq_get(vm,-3)),"get Host");
    require(SQ_SUCCEEDED(sq_createinstance(vm,-1)),"create Host"); sq_remove(vm,-2);
    sq_setinstanceup(vm,-1,&native); require(SQ_SUCCEEDED(sq_newslot(vm,-3,SQFalse)),"publish receiver");
    sq_pop(vm,1);
    evaluate(vm,
        "host.name(\"name\");\n"
        "host.three(-3,17,29);\n"
        "if (host.truth(19,7) != true) throw \"truth\";\n"
        "if (host.number(19,7) != 256) throw \"number\";\n"
        "host.zero();\n"
        "host.one(37.9);\n"
        "if (host.draw(-2,3,4,5,host,6,7,8,0.375) != 1234) throw \"draw\";\n"
        "if (host.weakref().ref() != host) throw \"weak reference\";\n"
        "local caught = false;\n"
        "try { host.three(-3,17.0,29); } catch(e) { caught = true; }\n"
        "if (!caught) throw \"strict arguments\";\n"
        "host.one(\"bad\");\n");
    require(native_calls == before + 5 && native.value == 37, "all method families and rejected argument");
}
void push_owned_userdata(HSQUIRRELVM vm) {
    sq_newuserdata(vm, 8); sq_setreleasehook(vm,-1,release_userdata);
}
void ownership(HSQUIRRELVM vm) {
    Top restore(vm);
    const auto saved_consumed=consumed, saved_released=released;
    for (auto fn : {kinoko_native_integer_pair_entry,kinoko_native_create_event_callback,kinoko_native_string_object_callback}) {
        const auto base=sq_gettop(vm);
        auto callback = fn == kinoko_native_integer_pair_entry ? reinterpret_cast<void*>(pair_id) :
            fn == kinoko_native_create_event_callback ? reinterpret_cast<void*>(pair_name) : reinterpret_cast<void*>(one_name);
        captured_closure(vm,fn,callback); sq_pushroottable(vm);
        if (fn == kinoko_native_integer_pair_entry) sq_pushinteger(vm,42);
        else sq_pushstring(vm,fn == kinoko_native_string_object_callback ? "one" : "pair",-1);
        push_owned_userdata(vm);
        if (fn != kinoko_native_string_object_callback) push_owned_userdata(vm);
        const auto arguments=fn == kinoko_native_string_object_callback ? 3 : 4;
        require(SQ_SUCCEEDED(kinoko_sq_call(vm, arguments, SQFalse, SQTrue)),"by-value real native callback");
        top(vm,base+1,"sq_call retains native closure"); sq_pop(vm,1);
    }
    require(consumed == saved_consumed+5 && released == saved_released+5,"exactly once external consumption and internal final release");
    // A non-integer ID must not transfer any handles or call the target.
    captured_closure(vm,kinoko_native_integer_pair_entry,reinterpret_cast<void*>(pair_id));
    sq_pushroottable(vm); sq_pushfloat(vm,42); push_owned_userdata(vm); push_owned_userdata(vm);
    require(SQ_FAILED(kinoko_sq_call(vm, 4, SQFalse, SQFalse)),"wrong id rejected");
    sq_pop(vm,1);
    require(consumed == saved_consumed+5 && released == saved_released+7,"failure does not create/leak external handles");
}
SQInteger read_property(HSQUIRRELVM vm) {
    require(receiver == vm && sq_gettop(vm)==1,"getter receiver and frame");
    sq_pushinteger(vm,property_value); return 1;
}
SQInteger write_property(HSQUIRRELVM vm) {
    require(receiver == vm && sq_gettop(vm)==2,"setter receiver and frame");
    property_value=get_integer(vm,2); return 0;
}
SQInteger fail_property(HSQUIRRELVM vm) { return sq_throwerror(vm,"inner failure"); }
void property_table(HSQUIRRELVM vm, SQFUNCTION callback) {
    sq_newtable(vm); sq_pushstring(vm,"value",-1); sq_newclosure(vm,callback,0);
    require(SQ_SUCCEEDED(sq_newslot(vm,-3,SQFalse)),"property lookup table");
}
void properties(HSQUIRRELVM vm) {
    Top restore(vm);
    for (int write=0;write<2;++write) {
        const auto base=sq_gettop(vm);
        property_table(vm,write ? write_property : read_property);
        sq_newclosure(vm,write ? kinoko_native_property_get_callback : kinoko_native_property_set_callback,1);
        sq_pushroottable(vm); sq_pushstring(vm,"value",-1);
        if (write) sq_pushinteger(vm,779);
        require(SQ_SUCCEEDED(kinoko_sq_call(vm, write ? 3 : 2, SQTrue, SQFalse)),"property dispatch call");
        require(write ? sq_gettype(vm,-1)==OT_NULL : get_integer(vm)==property_value,"getter/setter returns");
        sq_settop(vm,base);
    }
    require(property_value==779,"setter passed value");
    property_table(vm,read_property); sq_newclosure(vm,kinoko_native_property_set_callback,1);
    sq_pushroottable(vm); sq_pushstring(vm,"absent",-1);
    require(SQ_FAILED(kinoko_sq_call(vm, 2, SQFalse, SQFalse)),"missing member throws"); sq_pop(vm,1);
    // Original native entry ignores inner sq_call failure. Assert that unusual
    // result/stack convention directly instead of silently 'fixing' behavior.
    const auto base=sq_gettop(vm);
    sq_pushroottable(vm); sq_pushstring(vm,"value",-1); property_table(vm,fail_property);
    require(kinoko_native_property_set_callback(vm)==1,"legacy getter return despite inner failure");
    top(vm,base+4,"failed inner call retains closure without invented cleanup");
}
void migrated_adapters(HSQUIRRELVM vm) {
    Top restore(vm);
    const auto base = sq_gettop(vm);
    auto truth = [&](auto push, int expected) {
        sq_settop(vm, base); push();
        require(kinoko_native_truthy_entry(vm, base + 1) == expected, "source truth conversion");
    };
    truth([&]{ sq_pushnull(vm); }, 0);
    truth([&]{ sq_pushbool(vm, SQFalse); }, 0);
    truth([&]{ sq_pushbool(vm, SQTrue); }, 1);
    truth([&]{ sq_pushinteger(vm, 0); }, 0);
    truth([&]{ sq_pushinteger(vm, -7); }, 1);
    truth([&]{ sq_pushfloat(vm, 0.0f); }, 0);
    truth([&]{ sq_pushfloat(vm, -0.5f); }, 1);
    truth([&]{ sq_pushstring(vm, "value", -1); }, 1);
    truth([&]{ sq_newtable(vm); }, 1);

    sq_settop(vm, base); sq_pushstring(vm, "loaded", -1);
    const auto before = native_calls;
    require(kinoko_native_string_bool_entry(reinterpret_cast<void*>(bool_name), vm, base + 1) == 1,
        "single string adapter return count");
    SQBool boolean = SQTrue; require(SQ_SUCCEEDED(sq_getbool(vm, -1, &boolean)) && boolean == SQFalse,
        "single string adapter preserves low-byte BOOL conversion");
    require(native_calls == before + 1, "single string callback called");

    sq_settop(vm, base); sq_pushstring(vm, "table", -1); push_owned_userdata(vm);
    const auto consumed_before = consumed, released_before = released;
    require(kinoko_native_string_object_entry(reinterpret_cast<void*>(string_object), vm, base + 1) == 1,
        "string/object adapter return count");
    require(consumed == consumed_before + 1, "string/object callback consumes one external handle");
    sq_settop(vm, base); sq_collectgarbage(vm);
    require(released == released_before + 1, "string/object stack ownership releases exactly once");

    sq_pushstring(vm, "table", -1); push_owned_userdata(vm);
    require(kinoko_native_string_object_entry(nullptr, vm, base + 1) == 0, "null string/object callback");
    sq_settop(vm, base); sq_collectgarbage(vm);
    require(released == released_before + 2, "null callback balances temporary external handle");

    sq_pushstring(vm, "bgm", -1); sq_pushinteger(vm, 2); sq_pushinteger(vm, 3); sq_pushstring(vm, "truthy", -1);
    require(kinoko_native_string_two_integer_truth_entry(reinterpret_cast<void*>(play_four), vm, base + 1) == 0,
        "four argument source adapter");
    sq_settop(vm, base); sq_pushstring(vm, "se", -1); sq_pushinteger(vm, 4); sq_pushinteger(vm, 5);
    sq_pushinteger(vm, 6); sq_pushnull(vm);
    require(kinoko_native_string_three_integer_truth_entry(reinterpret_cast<void*>(play_five), vm, base + 1) == 0,
        "five argument source adapter");

    sq_settop(vm, base); captured_closure(vm, kinoko_native_integer_entry, reinterpret_cast<void*>(integer_callback));
    sq_pushroottable(vm); sq_pushinteger(vm, -44);
    require(SQ_SUCCEEDED(kinoko_sq_call(vm, 2, SQFalse, SQFalse)), "captured integer wrapper");
    sq_settop(vm, base); captured_closure(vm, kinoko_native_two_floats_entry, reinterpret_cast<void*>(float_callback));
    sq_pushroottable(vm); sq_pushfloat(vm, 1.5f); sq_pushfloat(vm, -2.25f);
    require(SQ_SUCCEEDED(kinoko_sq_call(vm, 3, SQFalse, SQFalse)), "captured float wrapper");
    require(native_calls == before + 5, "all migrated callbacks invoked");
    sq_settop(vm, base);
}
void invalid_and_optional(HSQUIRRELVM vm) {
    Top restore(vm);
    const auto base=sq_gettop(vm);
    for (int32_t index : {INT_MIN,-100,0,100,INT_MAX}) {
        require(kinoko_native_three_integer_callback_entry(&native, nullptr, vm, index)<0,"invalid index checked before API");
        require(kinoko_native_two_integer_callback_entry(nullptr, vm, index)<0,"two argument index arithmetic bounded");
        require(kinoko_native_string_pair_callback_entry(reinterpret_cast<void*>(pair_name), vm, index)<0,"pair argument index bounded");
    }
    const auto transfers_before = consumed;
    sq_pushstring(vm,"pair",-1); push_owned_userdata(vm); push_owned_userdata(vm);
    require(kinoko_native_string_pair_callback_entry(reinterpret_cast<void*>(pair_name), vm, -3)<0,
        "pair conversion preserves positive-index-only rule");
    require(consumed==transfers_before,"negative pair indices transfer no references");
    sq_settop(vm,base);
    for (size_t size = 0; size < sizeof(void*); ++size) {
        push_instance(vm); sq_newuserdata(vm,size); void* output[2]{nullptr, &native};
        kinoko_native_capture_receiver_pair(vm, output);
        require(output[0] == &native && !output[1],"short capture rejected"); sq_settop(vm,base);
    }
    push_instance(vm); sq_newuserdata(vm, sizeof(void*)); sq_settypetag(vm,-1,&native);
    void* output[2]{nullptr, &native}; kinoko_native_capture_receiver_pair(vm, output);
    require(!output[1],"cdecl captures must be untagged"); sq_settop(vm,base);
    sq_pushstring(vm,"optional",-1);
    require(kinoko_native_string_only_callback_entry(nullptr, vm, 1)==0,"optional null string callback");
    require(kinoko_native_string_only_callback_entry(reinterpret_cast<void*>(optional_name), vm, 1)==0,"optional string callback");
    sq_settop(vm,base); sq_pushinteger(vm,-5); sq_pushinteger(vm,13);
    require(kinoko_native_two_integer_callback_entry(nullptr, vm, 1)==0,"optional null pair callback");
    require(kinoko_native_two_integer_callback_entry(reinterpret_cast<void*>(optional_two), vm, 1)==0,"optional two integers callback");
    sq_settop(vm,base);
    register_root(vm,"constant",kinoko_native_integer_result_entry,reinterpret_cast<void*>(constant));
    register_root(vm,"none",kinoko_native_integer_result_entry,nullptr);
    evaluate(vm,"if (constant() != -971) throw \"constant\";\nif (none() != 0) throw \"null target\";\n");
}
}
int main() {
    try {
        for (int pass=0;pass<8;++pass) {
            Machine machine; auto vm=machine.get(); active_vm=vm;
            methods(vm); ownership(vm); properties(vm); migrated_adapters(vm); invalid_and_optional(vm);
            sq_newthread(vm,64);
            HSQUIRRELVM child=nullptr; require(SQ_SUCCEEDED(sq_getthread(vm,-1,&child)),"real child VM");
            active_vm=child; properties(child); ownership(child); top(child,0,"child frames balanced");
            active_vm=vm; sq_pop(vm,1); top(vm,0,"root frames balanced");
            std::printf("native calls pass %d: receiver, ownership, dispatch, stack, child VM OK\n",pass+1);
        }
        return 0;
    } catch(const std::exception& error) { std::fprintf(stderr,"FAIL: %s\n",error.what()); return 1; }
}
