#include "kinoko/squirrel_native_arguments.h"
#include "kinoko/squirrel_host_compat.h"
#include "kinoko/squirrel_host_object.hpp"
#include "kinoko/squirrel_pair.hpp"
#include "kinoko/squirrel_object.h"
#include "kinoko/squirrel_source_runtime.h"
#include "sqpcheader.h"
#include "sqvm.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <utility>

using namespace kinoko::script;

// These are the game's narrow host services, not mocks for Squirrel. Every
// object/VM operation below executes the actual vendored 2.2.2 implementation.
extern "C" {
struct SQVM *kinoko_primary_vm = nullptr;
const void* kinoko_squirrel_object_vtable(void) { static const int tag = 1; return &tag; }
void* kinoko_native_void_type(void) { static int tag = 2; return &tag; }
void kinoko_trace(const char*) {}
void kinoko_trace_i32(const char*, int32_t) {}
void kinoko_trace_squirrel_name(const char*, int32_t) {}
void kinoko_host_free_allocation(int32_t* p) { std::free(p); }
}

namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message); // Runs in Release too.
}
SQVM* exchange_vm(SQVM* vm) {
    return std::exchange(kinoko_primary_vm, vm);
}
class Machine final {
public:
    Machine() : vm_(kinoko_sq_open(64)) {
        require(vm_ != nullptr, "open VM");
        kinoko_primary_vm = vm_;
        kinoko_sq_set_context_exchange(exchange_vm);
    }
    ~Machine() {
        kinoko_sq_set_context_exchange(nullptr);
        sq_close(vm_);
        kinoko_primary_vm = nullptr;
    }
    HSQUIRRELVM get() const { return vm_; }
    Machine(const Machine&) = delete;
    Machine& operator=(const Machine&) = delete;
private:
    HSQUIRRELVM vm_;
};
class HostObject final {
public:
    HostObject() { kinoko_sqplus_object_initialize(&storage); }
    ~HostObject() { kinoko_sqplus_object_destroy(&storage); }
    HostObject(const HostObject&) = delete;
    HostObject& operator=(const HostObject&) = delete;
    int32_t* data() { return reinterpret_cast<int32_t*>(&storage); }
    ObjectView view() { return ObjectView(&storage); }
    void capture(HSQUIRRELVM vm) { view().capture(vm, -1); sq_pop(vm, 1); }
    void table() { kinoko_sqplus_object_new_table(&storage); }
    void integer(HSQUIRRELVM vm, int value) { sq_pushinteger(vm, value); capture(vm); }
    void string(HSQUIRRELVM vm, const char* value) { sq_pushstring(vm, value, -1); capture(vm); }
    ObjectStorage storage{};
};
int userdata_releases = 0, instance_releases = 0, constructor_calls = 0;
SQInteger release_userdata(SQUserPointer, SQInteger) { ++userdata_releases; return 0; }
SQInteger release_instance(SQUserPointer, SQInteger) { ++instance_releases; return 0; }
SQInteger constructor(HSQUIRRELVM) { ++constructor_calls; return 0; }
void push_owned_userdata(HSQUIRRELVM vm) {
    sq_newuserdata(vm, 32);
    sq_setreleasehook(vm, -1, release_userdata);
}
void require_top(HSQUIRRELVM vm, SQInteger top, const char* name) {
    require(sq_gettop(vm) == top, name);
}

void ownership(HSQUIRRELVM vm) {
    const auto top = sq_gettop(vm);
    const int released = userdata_releases;
    HostObject first, copy, replacement;
    require(kinoko_sqplus_object_is_null(first.data()) == 1, "default null object");
    require(first.storage.vtable == kinoko_squirrel_object_vtable(), "original vtable identity");
    push_owned_userdata(vm);
    require(kinoko_sqplus_object_capture(first.data(), -1) == OT_USERDATA, "capture returns type");
    sq_pop(vm, 1);
    require(kinoko_sqplus_object_copy_construct(copy.data(), first.data()) == copy.data(), "copy construction result");
    require(kinoko_sqplus_object_assign(first.data(), first.data()) == first.data(), "self-assignment result");
    require(userdata_releases == released, "self-assignment must retain before release");
    require(kinoko_sqplus_object_reset(first.data()) == &first.storage.value, "reset returns payload address");
    require(userdata_releases == released, "copy keeps userdata alive");
    push_owned_userdata(vm);
    replacement.capture(vm);
    require(kinoko_sqplus_object_assign(replacement.data(), copy.data()) == replacement.data(), "assign object result");
    require(userdata_releases == released + 1, "assignment releases previous value exactly once");
    kinoko_sqplus_object_reset(copy.data());
    require(userdata_releases == released + 1, "second owner keeps userdata alive");
    kinoko_sqplus_object_reset(replacement.data());
    require(userdata_releases == released + 2, "last external reference releases userdata");
    require(kinoko_sqplus_object_destroy(replacement.data()) == &replacement.storage.value, "destructor result");
    require(kinoko_sqplus_object_initialize(nullptr) == 0 && kinoko_sqplus_object_reset(nullptr) == 0, "null constructor/reset");
    require(kinoko_sqplus_object_destroy(nullptr) == 0 && kinoko_sqplus_object_capture(nullptr, 1) == 0, "null destroy/capture");
    require_top(vm, top, "ownership preserves VM stack");

    // Real external references through deliberately unaligned legacy storage.
    for (size_t offset = 0; offset < alignof(ObjectStorage); ++offset) {
        std::array<unsigned char, sizeof(ObjectStorage) + alignof(ObjectStorage) + 1> buffer;
        buffer.fill(0xa5);
        auto* slot = buffer.data() + 1 + offset;
        require(kinoko_sqplus_object_initialize(slot) == slot, "legacy default-constructor alias");
        sq_pushstring(vm, "unaligned-owner", -1);
        HSQOBJECT borrowed;
        sq_getstackobj(vm, -1, &borrowed);
        require(kinoko_sqplus_object_construct_value(slot, borrowed._type, data_bits(borrowed)) == slot, "pair constructor");
        sq_pop(vm, 1);
        require(kinoko_sqplus_object_size(slot) == 15, "unaligned object uses actual string length");
        kinoko_sqplus_object_destroy(slot);
        for (size_t i = 0; i < buffer.size(); ++i)
            if (i < 1 + offset || i >= 1 + offset + sizeof(ObjectStorage)) require(buffer[i] == 0xa5, "wrapper canary");
    }
    require_top(vm, top, "unaligned owner stack balance");
}

void tables_arrays_and_iteration(HSQUIRRELVM vm) {
    const auto top = sq_gettop(vm);
    HostObject table, key, value, result, array;
    table.table();
    key.integer(vm, 2);
    value.integer(vm, 37);
    require(kinoko_sqplus_object_raw_set_object(table.data(), key.data(), value.data()) == 1, "object-key rawset");
    require(kinoko_sqplus_object_get_index_integer(table.data(), 2) == 37, "integer getter");
    require(kinoko_sqplus_object_get_index_integer(table.data(), -999) == 0, "missing integer key returns zero");
    // Regression: these keys must never be dereferenced by trace argument evaluation.
    require(kinoko_sqplus_object_set_index_string(table.data(), 1, "text") == 1, "small integer string key");
    require(std::string(kinoko_sqplus_object_get_index_string(table.data(), 1)) == "text", "string getter");
    require(kinoko_sqplus_object_get_index_string(table.data(), 2) == 0, "wrong string type returns null");
    require(kinoko_sqplus_object_raw_set_name(table.data(), "answer", value.data()) == 1, "string-key rawset");
    require(kinoko_sqplus_object_get_value(table.data(), result.data(), "answer") == result.data(), "named lookup result pointer");
    require(result.storage.value._type == OT_INTEGER && result.storage.value._unVal.nInteger == 37, "named lookup copies entire pair");
    kinoko_sqplus_object_reset(result.data());
    kinoko_sqplus_object_get_value(table.data(), result.data(), "missing");
    require(result.storage.value._type == OT_NULL, "missing named lookup initializes null");
    require(kinoko_sqplus_object_exists(table.data(), "answer") == 1 && kinoko_sqplus_object_exists(table.data(), "absent") == 0, "slot existence");
    require(kinoko_sqplus_object_size(table.data()) == 3, "table size");
    require(kinoko_sqplus_object_type(table.data()) == OT_TABLE, "type getter");

    int native = 77;
    key.integer(vm, 3);
    sq_pushuserpointer(vm, &native);
    value.capture(vm);
    kinoko_sqplus_object_raw_set_object(table.data(), key.data(), value.data());
    require(kinoko_sqplus_object_get_index_userpointer(table.data(), 3) == &native, "user-pointer getter");
    require(kinoko_sqplus_object_get_index_userpointer(table.data(), 2) == 0, "wrong user-pointer type");

    require(kinoko_sqplus_object_new_array(array.data(), 0) == array.data(), "array constructor");
    for (int i = 0; i < 4; ++i) {
        value.integer(vm, i + 10);
        require(kinoko_sqplus_object_append(array.data(), value.data()) == vm, "append returns VM address");
    }
    require(kinoko_sqplus_object_size(array.data()) == 4, "array size");
    require(kinoko_sqplus_object_reverse(array.data()) == 1, "array reverse");
    require(kinoko_sqplus_object_get_index_integer(array.data(), 0) == 13 && kinoko_sqplus_object_get_index_integer(array.data(), 3) == 10, "reverse contents");
    require(kinoko_sqplus_object_append(table.data(), value.data()) == 0, "append rejected for nonarray");
    require_top(vm, top, "balanced object operations");

    require(kinoko_sqplus_object_begin_iteration(array.data()) == 1, "begin iteration");
    require_top(vm, top + 2, "iteration keeps container and iterator");
    int count = 0, sum = 0;
    while (kinoko_sqplus_object_next(key.data(), value.data())) {
        require_top(vm, top + 2, "next retains iterator only");
        require(key.storage.value._unVal.nInteger == count, "array iteration order");
        sum += static_cast<int>(value.storage.value._unVal.nInteger);
        require(++count <= 4, "iteration terminates");
    }
    require(count == 4 && sum == 46, "iteration values");
    require_top(vm, top + 2, "failed next preserves iterator stack");
    require(kinoko_sqplus_object_end_iteration() == vm, "end iteration returns VM");
    value.integer(vm, 9);
    require(kinoko_sqplus_object_begin_iteration(value.data()) == 0, "integer not iterable");
    require_top(vm, top, "end iteration balances stack");
}

void userdata_delegates_and_types(HSQUIRRELVM vm) {
    const auto top = sq_gettop(vm);
    HostObject table, delegate, captured_delegate, null_object, klass, instance, scalar;
    table.table(); delegate.table();
    int tag = 9, previous = 0, previous_tag = 0;
    void* out = nullptr;
    void* out_tag = nullptr;
    require(kinoko_sqplus_object_new_userdata(delegate.data(), "payload", 20, &tag) == 1, "create named userdata");
    require(kinoko_sqplus_object_get_userdata(delegate.data(), "payload", &out, &out_tag) == 1, "get named userdata");
    require(out != 0 && out_tag == &tag, "userdata and tag outputs");
    require(kinoko_sqplus_object_set_delegate(table.data(), delegate.data()) == 1, "set delegate");
    require(kinoko_sqplus_object_get_userdata(table.data(), "payload", &out, nullptr) == 1, "normal lookup follows delegate");
    require(kinoko_sqplus_object_raw_get_userdata(table.data(), "payload", &out, nullptr) == 0, "raw lookup does not follow delegate");
    require(kinoko_sqplus_object_raw_get_userdata(delegate.data(), "payload", &out, nullptr) == 1, "raw userdata lookup");
    require(kinoko_sqplus_object_get_delegate(table.data(), captured_delegate.data()) == captured_delegate.data(), "delegate result address");
    require(captured_delegate.storage.value._type == OT_TABLE && data_bits(captured_delegate.storage.value) == data_bits(delegate.storage.value), "delegate external reference");
    scalar.integer(vm, 5);
    kinoko_sqplus_object_raw_set_name(table.data(), "scalar", scalar.data());
    out = &previous; out_tag = &previous_tag;
    require(kinoko_sqplus_object_get_userdata(table.data(), "scalar", &out, &out_tag) == 1, "lookup-success result despite conversion failure");
    require(out == &previous && out_tag == &previous_tag, "failed userdata conversion leaves outputs unchanged");
    require(kinoko_sqplus_object_get_userdata(table.data(), "absent", &out, nullptr) == 0 && out == &previous, "missing userdata output unchanged");
    require(kinoko_sqplus_object_set_delegate(table.data(), scalar.data()) == 0, "invalid delegate type rejected");
    require(kinoko_sqplus_object_set_delegate(table.data(), null_object.data()) == 1, "clear delegate");

    sq_newclass(vm, SQFalse);
    sq_settypetag(vm, -1, &tag);
    klass.capture(vm);
    require(kinoko_sqplus_object_new_instance(instance.data(), klass.data()) == instance.data(), "create instance without constructor");
    require(instance.storage.value._type == OT_INSTANCE && kinoko_sqplus_object_size(klass.data()) == 0, "instance type and restricted size");
    require(kinoko_sqplus_object_set_instance(instance.data(), &out) == 1, "set instance native pointer");
    require(kinoko_sqplus_object_instance(instance.data(), &tag) == &out, "get instance by type tag");
    int different_tag = 0;
    require(kinoko_sqplus_object_instance(instance.data(), &different_tag) == 0, "wrong tag returns null");
    sq_getlasterror(vm);
    require(sq_gettype(vm, -1) == OT_NULL, "wrong instance tag clears error as before");
    sq_pop(vm, 1);
    require(kinoko_sqplus_object_typetag(instance.data(), &out_tag) == 1 && out_tag == &tag, "instance type tag");
    require(kinoko_sqplus_object_typetag(klass.data(), &out_tag) == 1 && out_tag == &tag, "class type tag");
    out_tag = &previous_tag;
    require(kinoko_sqplus_object_typetag(scalar.data(), &out_tag) == 0 && out_tag == &previous_tag, "failed object tag leaves output");
    kinoko_sqplus_object_reset(instance.data());
    kinoko_sqplus_object_new_instance(instance.data(), scalar.data());
    require(instance.storage.value._type == OT_NULL, "invalid class produces null wrapper");
    sq_getlasterror(vm);
    require(sq_gettype(vm, -1) == OT_STRING, "source factory preserves invalid-class error");
    sq_pop(vm, 1);
    require_top(vm, top, "userdata/delegate/type operations balanced");
}

SQInteger host_callback(HSQUIRRELVM vm) {
    if (kinoko_primary_vm != vm) return sq_throwerror(vm, "wrong host VM");
    HostObject table;
    table.table();
    if (kinoko_sqplus_object_set_index_string(table.data(), 1, "child") != 1)
        return sq_throwerror(vm, "child rawset failed");
    sq_pushinteger(vm, kinoko_sqplus_object_size(table.data()));
    return 1;
}
void threads(HSQUIRRELVM vm) {
    const auto top = sq_gettop(vm);
    sq_pushroottable(vm);
    sq_pushstring(vm, "host_callback", -1);
    sq_newclosure(vm, host_callback, 0);
    require(SQ_SUCCEEDED(sq_newslot(vm, -3, SQFalse)), "register host callback");
    sq_pop(vm, 1);
    HostObject thread_owner, weak;
    auto* child = sq_newthread(vm, 32);
    sq_weakref(vm, -1);
    weak.capture(vm);
    require(kinoko_sqplus_object_assign_thread(thread_owner.data(), child) == thread_owner.data(), "thread assignment result");
    require(thread_owner.storage.value._type == OT_THREAD && data_bits(thread_owner.storage.value) == reinterpret_cast<intptr_t>(child), "thread type pair");
    sq_pop(vm, 1); // External owner must now keep the child alive.
    require(SQ_SUCCEEDED(sq_compilebuffer(child, "return host_callback();", 23, "host-thread", SQFalse)), "child compile");
    sq_pushroottable(child);
    require(SQ_SUCCEEDED(kinoko_sq_call(child, 1, SQTrue, SQFalse)), "child invokes host wrapper on child VM");
    SQInteger result = 0;
    require(SQ_SUCCEEDED(sq_getinteger(child, -1, &result)) && result == 1, "child result");
    require(kinoko_primary_vm == vm, "host receiver restored");
    sq_settop(child, 0);
    // Exercise the old stack-reservation path while retaining the input thread.
    while (static_cast<SQUnsignedInteger>(vm->_top) < vm->_stack.size()) sq_pushinteger(vm, 17);
    const auto full_top = sq_gettop(vm);
    const auto capacity = vm->_stack.size();
    kinoko_sqplus_object_assign_thread(thread_owner.data(), child);
    require_top(vm, full_top, "thread assignment after stack growth");
    require(vm->_stack.size() > capacity, "thread push reserves source VM stack");
    sq_settop(vm, top);
    require(kinoko_sqplus_object_assign_thread(thread_owner.data(), nullptr) == thread_owner.data(), "clear thread wrapper");
    weak.view().push(vm);
    require(SQ_SUCCEEDED(sq_getweakrefval(vm, -1)) && sq_gettype(vm, -1) == OT_NULL, "released child invalidates weak reference");
    sq_pop(vm, 2);
    require_top(vm, top, "thread operations balanced");
}

int callback_tag = 0;
void* const callback_identity = &callback_tag;
SQInteger argument_callback(HSQUIRRELVM vm) {
    int32_t integer = 0;
    const char* text = nullptr;
    std::array<int32_t, sizeof(HSQOBJECT) / sizeof(int32_t)> borrowed{};
    float number = 0;
    if (sq_gettop(vm) != 5 || kinoko_native_target_from_userdata(vm) != callback_identity ||
        kinoko_native_callback_from_stack(vm) != callback_identity ||
        !kinoko_native_integer_arg(vm, 2, &integer) || integer != 19 ||
        !kinoko_native_float_arg(vm, 3, &number) || number != 2.5f ||
        !kinoko_native_string_arg(vm, 4, &text) || std::string(text) != "ok" ||
        !kinoko_native_value_pair(vm, 2, borrowed.data()) || pair::read(borrowed.data())._type != OT_INTEGER ||
        pair::read(borrowed.data())._unVal.nInteger != 19)
        return sq_throwerror(vm, "native argument contract");
    HostObject owned;
    if (!kinoko_squirrel_pair_from_stack(vm, 4, owned.data()) || kinoko_sqplus_object_size(owned.data()) != 2)
        return sq_throwerror(vm, "owning argument contract");
    sq_pushinteger(vm, integer + static_cast<int>(number));
    return 1;
}
void native_arguments(HSQUIRRELVM vm) {
    const auto top = sq_gettop(vm);
    require(kinoko_native_target_from_userdata(nullptr) == 0 && kinoko_native_callback_from_stack(nullptr) == 0, "null native VM");
    require(kinoko_native_target_from_userdata(vm) == 0 && kinoko_native_callback_from_stack(vm) == 0, "empty native stack");
    int32_t integer = 91;
    const char sentinel[] = "unchanged";
    const char* text = sentinel;
    std::array<int32_t, sizeof(HSQOBJECT) / sizeof(int32_t)> output{93, 94};
    const auto previous = output;
    float number = 9.5f;
    sq_pushfloat(vm, 2.5f);
    require(!kinoko_native_integer_arg(vm, -1, &integer) && integer == 91, "do not coerce float to native integer");
    require(!kinoko_native_string_arg(vm, -1, &text) && text == sentinel, "wrong string argument unchanged");
    require(kinoko_native_float_arg(vm, -1, &number) && number == 2.5f, "float argument");
    require(!kinoko_native_float_arg(vm, -1, nullptr), "null float output rejected");
    // The old first-call diagnostic used an uninitialized userdata pointer here.
    require(kinoko_native_target_from_userdata(vm) == 0 && kinoko_native_callback_from_stack(vm) == 0, "wrong userdata type safe in diagnostics");
    require(!kinoko_native_value_pair(vm, 0, output.data()) && !kinoko_native_value_pair(vm, 2, output.data()), "argument index bounds");
    require(output == previous, "invalid borrowed pair unchanged");
    require(!kinoko_native_value_pair(nullptr, 1, output.data()) && !kinoko_native_value_pair(vm, 1, nullptr), "borrowed output guards");
    HostObject invalid;
    require(!kinoko_squirrel_pair_from_stack(vm, 2, invalid.data()) && invalid.storage.value._type == OT_NULL, "owning index bounds");
    sq_pop(vm, 1);
    sq_pushinteger(vm, 11);
    require(!kinoko_native_float_arg(vm, -1, &number) && number == 2.5f, "do not coerce integer to native float");
    require(kinoko_native_integer_arg(vm, -1, &integer) && integer == 11, "strict integer argument");
    require(!kinoko_native_integer_arg(vm, -1, nullptr), "null integer output rejected");
    sq_getlasterror(vm);
    const SQChar* message = nullptr;
    require(SQ_SUCCEEDED(sq_getstring(vm, -1, &message)) && std::string(message) == "Incorrect function argument", "original native error text");
    sq_pop(vm, 2);
    sq_pushstring(vm, "native-text", -1);
    require(kinoko_native_string_arg(vm, -1, &text) && std::string(text) == "native-text", "strict string argument");
    require(!kinoko_native_string_arg(vm, -1, nullptr), "null string output rejected");
    sq_pop(vm, 1);
    void* payload = sq_newuserdata(vm, sizeof(callback_identity));
    std::memcpy(payload, &callback_identity, sizeof(callback_identity));
    require(kinoko_native_callback_from_stack(vm) == callback_identity, "untagged callback payload");
    sq_settypetag(vm, -1, &integer);
    require(kinoko_native_callback_from_stack(vm) == 0, "callback tag must be null");
    require(kinoko_native_target_from_userdata(vm) == callback_identity, "target wrapper accepts original tagged payload");
    sq_pop(vm, 1);

    sq_pushroottable(vm);
    sq_pushstring(vm, "native_arguments", -1);
    payload = sq_newuserdata(vm, sizeof(callback_identity));
    std::memcpy(payload, &callback_identity, sizeof(callback_identity));
    sq_newclosure(vm, argument_callback, 1);
    require(SQ_SUCCEEDED(sq_newslot(vm, -3, SQFalse)), "register native argument closure");
    sq_pop(vm, 1);
    const char program[] = "return native_arguments(19, 2.5, \"ok\");";
    require(SQ_SUCCEEDED(sq_compilebuffer(vm, program, sizeof(program) - 1, "native-arguments", SQFalse)), "compile native argument call");
    sq_pushroottable(vm);
    require(SQ_SUCCEEDED(kinoko_sq_call(vm, 1, SQTrue, SQFalse)), "execute real closure with captured userdata");
    SQInteger result = 0;
    require(SQ_SUCCEEDED(sq_getinteger(vm, -1, &result)) && result == 21, "native argument result");
    // 2.2.2 sq_call pops its arguments, but retains the called closure.
    require_top(vm, top + 2, "source call leaves closure and result");
    require(sq_gettype(vm, -2) == OT_CLOSURE, "called closure retained");
    sq_pop(vm, 2);
    sq_reseterror(vm);
    require_top(vm, top, "native argument helpers preserve stack");
}

void native_instances(HSQUIRRELVM vm) {
    const auto top = sq_gettop(vm);
    HostObject base, excluded;
    int base_tag = 1, excluded_tag = 2, type_tag = 3, native_data = 99;
    sq_newclass(vm, SQFalse); sq_settypetag(vm, -1, &base_tag); base.capture(vm);
    sq_newclass(vm, SQFalse); sq_settypetag(vm, -1, &excluded_tag); excluded.capture(vm);
    sq_pushroottable(vm);
    sq_pushstring(vm, "HostNative", -1);
    sq_newclass(vm, SQFalse);
    sq_settypetag(vm, -1, &type_tag);
    sq_pushstring(vm, "__ot", -1); sq_pushnull(vm);
    require(SQ_SUCCEEDED(sq_newslot(vm, -3, SQFalse)), "declare native object map");
    sq_pushstring(vm, "__ca", -1); sq_newarray(vm, 0);
    base.view().push(vm); sq_arrayappend(vm, -2);
    excluded.view().push(vm); sq_arrayappend(vm, -2);
    require(SQ_SUCCEEDED(sq_newslot(vm, -3, SQFalse)), "declare class array");
    sq_pushstring(vm, "constructor", -1); sq_newclosure(vm, constructor, 0);
    require(SQ_SUCCEEDED(sq_newslot(vm, -3, SQFalse)), "declare constructor");
    require(SQ_SUCCEEDED(sq_newslot(vm, -3, SQFalse)), "register class");
    sq_pop(vm, 1);
    const int before_release = instance_releases, before_constructor = constructor_calls;
    require(kinoko_native_instance_create(vm, "HostNative", &native_data, release_instance) == 1, "create native instance");
    require_top(vm, top + 1, "native creation leaves exactly the instance");
    require(constructor_calls == before_constructor, "native creation must NOT call script constructor");
    SQUserPointer actual = nullptr;
    require(SQ_SUCCEEDED(sq_getinstanceup(vm, -1, &actual, &type_tag)) && actual == &native_data, "native pointer/type association");
    sq_pushstring(vm, "__ot", -1);
    require(SQ_SUCCEEDED(sq_get(vm, -2)), "native map present");
    for (void* key : {kinoko_native_void_type(), static_cast<void*>(&base_tag)}) {
        sq_pushinteger(vm, reinterpret_cast<intptr_t>(key));
        require(SQ_SUCCEEDED(sq_rawget(vm, -2)), "base/void mapping present");
        require(SQ_SUCCEEDED(sq_getuserpointer(vm, -1, &actual)) && actual == &native_data, "base/void pointer value");
        sq_pop(vm, 1);
    }
    sq_pushinteger(vm, reinterpret_cast<intptr_t>(&excluded_tag));
    require(SQ_FAILED(sq_rawget(vm, -2)), "final __ca element stays excluded");
    sq_pop(vm, 1); // map
    require(instance_releases == before_release, "stack still owns native instance");
    sq_pop(vm, 1);
    require(instance_releases == before_release + 1, "native release hook executes exactly once");
    require(kinoko_native_instance_create(vm, "MissingNative", &native_data, nullptr) == 0, "missing native class fails");
    require_top(vm, top, "native failure restores incoming stack");
}
}

int main() {
    try {
        Machine machine;
        auto* vm = machine.get();
        for (int pass = 0; pass < 8; ++pass) {
            native_arguments(vm);
            ownership(vm);
            tables_arrays_and_iteration(vm);
            userdata_delegates_and_types(vm);
            threads(vm);
            native_instances(vm);
            require_top(vm, 0, "whole pass stack balance");
            sq_collectgarbage(vm);
        }
        std::puts("PASS: external ownership, typed host objects, integer keys, iteration, userdata, delegates, tags, child callbacks and native instances");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Host object contract failed: %s\n", error.what());
        return 1;
    }
}
