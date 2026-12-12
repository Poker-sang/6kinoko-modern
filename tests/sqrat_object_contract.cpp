#include "kinoko/sqrat_object_bridge.h"
#include "kinoko/act_script_class.hpp"
#include "kinoko/squirrel_binding_detail.hpp"
#include "squirrel_bridge_test_support.hpp"
#include <cstdlib>

extern "C" {
char kinoko_sqrat_trace_enabled = 0;
const void* kinoko_sqrat_object_vtable(void) { static const int identity = 1; return &identity; }
const void* kinoko_sqrat_root_vtable(void) { static const int identity = 2; return &identity; }
void kinoko_trace(const char*) {}
void kinoko_trace_i32(const char*, int32_t) {}
void kinoko_trace_squirrel_name(const char*, int32_t) {}
}
namespace {
using namespace bridge_test;
int released = 0, capture_calls = 0, error_handler_calls = 0;
SQInteger release(SQUserPointer, SQInteger) { ++released; return 0; }
SQInteger captured(HSQUIRRELVM vm) {
    require(receiver == vm, "native receiver follows actual child VM");
    require(sq_gettop(vm) == 3, "one user argument plus receiver plus capture");
    ++capture_calls;
    SQUserPointer payload = nullptr;
    if (sq_gettype(vm, -1) == OT_USERDATA) {
        require(SQ_SUCCEEDED(sq_getuserdata(vm, -1, &payload, nullptr)), "capture userdata");
        sq_pushinteger(vm, load<int32_t>(payload) + get_integer(vm, 2));
    } else sq_pushinteger(vm, get_integer(vm, -1) + get_integer(vm, 2));
    return 1;
}
SQInteger plain(HSQUIRRELVM vm) { require(sq_gettop(vm) == 1, "zero capture count"); sq_pushinteger(vm, 99); return 1; }
SQInteger handler(HSQUIRRELVM vm) { require(receiver == vm, "error handler VM receiver"); ++error_handler_calls; return 0; }

using Wrapper = kinoko::act::LayerObjectRecord;
Wrapper borrowed(const Pair& value) {
    return {kinoko_sqrat_root_vtable(), value.vm, value.words, 0, {}};
}

void virtual_entries(HSQUIRRELVM vm) {
    Top restore(vm);
    Pair value(vm);
    sq_newuserdata(vm, 8); sq_setreleasehook(vm, -1, release); value.capture();
    auto object = borrowed(value);
    std::array<unsigned char, sizeof(HSQOBJECT) + 2> output{};
#if INTPTR_MAX == INT32_MAX
    // Exercise the original ECX receiver and callee cleanup on Win32.
    using CopySlot = void* (__thiscall*)(void*, void*);
    using ReferenceSlot = void* (__thiscall*)(void*);
    using DeleteSlot = void* (__thiscall*)(void*, int32_t);
    const auto copy = reinterpret_cast<CopySlot>(&kinoko_sqrat_copy_object);
    const auto reference = reinterpret_cast<ReferenceSlot>(&kinoko_sqrat_object_reference);
    const auto destroy = reinterpret_cast<DeleteSlot>(&kinoko_sqrat_delete_object);
#else
    const auto copy = [](void* self, void* out) { return kinoko_sqrat_copy_object(self, nullptr, out); };
    const auto reference = [](void* self) { return kinoko_sqrat_object_reference(self, nullptr); };
    const auto destroy = [](void* self, int32_t flags) { return kinoko_sqrat_delete_object(self, nullptr, flags); };
#endif
    auto* out = output.data() + 1;
    require(copy(&object, out) == out, "const virtual returns hidden output address");
    require(load<HSQOBJECT>(out)._unVal.pUserData == value.get()._unVal.pUserData, "const virtual copies borrowed object");
    require(reference(&object) == object.value.data(), "reference virtual addresses host pair");
    const auto before = released;
    require(destroy(&object, 0) == &object, "borrowed destructor returns receiver");
    require(released == before && object.value == value.words && !object.owns_reference,
            "borrowed destructor does not release or overwrite pair");
    require(object.methods == kinoko_sqrat_object_vtable(), "destructor restores base vtable");

    // Transfer the sole external owner to a heap record freed by the deleting slot.
    auto* heap = static_cast<Wrapper*>(std::malloc(sizeof(Wrapper)));
    require(heap != nullptr, "heap wrapper allocation");
    object.owns_reference = 1;
    std::memcpy(heap, &object, sizeof(object));
    kinoko::script::pair::reset(value.data());
    require(destroy(heap, 1) == heap && released == before + 1, "owning deleting destructor releases exactly once");
}

void ownership(HSQUIRRELVM vm) {
    Top restore(vm);
    const auto base = sq_gettop(vm);
    constexpr auto guard = alignof(Wrapper);
    constexpr auto end = offsetof(Wrapper, owns_reference) + 1;
    for (size_t offset = guard; offset < 2 * guard; ++offset) {
        std::array<unsigned char, sizeof(Wrapper) + 3 * guard> bytes;
        bytes.fill(0xa7);
        auto* object = bytes.data() + offset;
        const kinoko::act::LayerObjectView view(object);
        require(kinoko_sqrat_root_construct(object, vm) == object, "construct returns object");
        require(view.get(&Wrapper::methods) == kinoko_sqrat_root_vtable(), "root vtable identity");
        require(view.get(&Wrapper::vm) == vm, "stored owning VM");
        require(view.get(&Wrapper::value)[0] == OT_TABLE && view.get(&Wrapper::owns_reference) == 1, "root pair and ownership");
        top(vm, base, "root construction balances stack");
        kinoko_sqrat_object_release(object);
        kinoko_sqrat_object_release(object);
        require(view.get(&Wrapper::methods) == kinoko_sqrat_object_vtable(), "base vtable after release");
        require(view.get(&Wrapper::vm) == vm, "release preserves VM field");
        const auto value = load<HSQOBJECT>(view.bytes(&Wrapper::value));
        require(value._type == OT_NULL && !kinoko::script::data_bits(value) && !view.get(&Wrapper::owns_reference),
                "idempotent null release");
        for (size_t i = 0; i < bytes.size(); ++i)
            if (i < offset || i >= offset + end)
                require(bytes[i] == 0xa7, "unaligned wrapper padding/canaries untouched");
    }
    Pair table(vm), fetched(vm), userdata(vm);
    require(kinoko_sqrat_new_table(vm, table.data()) == 1, "externally owned table");
    auto object = borrowed(table);
    sq_newuserdata(vm, 8); sq_setreleasehook(vm, -1, release); userdata.capture();
    const auto before = released;
    require(kinoko_sqrat_set_pair(vm, table.data(), "value", userdata.data()), "newslot userdata");
    kinoko_sqrat_release_pair(vm, userdata.data());
    require(kinoko_sqrat_get(&object, "value", fetched.data()), "get externally owned pair");
    require(kinoko_sqrat_bind_int(vm, table.data(), "value", 0), "replace table-owned userdata");
    require(released == before, "returned pair survives removal from table");
    kinoko_sqrat_release_pair(vm, fetched.data());
    kinoko_sqrat_release_pair(vm, fetched.data());
    require(released == before + 1, "external value released exactly once");
    require(!kinoko_sqrat_get(&object, "missing", fetched.data()), "missing lookup");
    require(fetched.get()._type == OT_NULL && !kinoko::script::data_bits(fetched.get()), "missing lookup resets output");
    top(vm, base, "ownership stack");
    // A depleted stack must not be padded out by the recovered trim helper.
    kinoko_sqrat_trim_stack(vm, base + 2); top(vm, base, "trim does not grow");
    sq_pushinteger(vm, 123);
    kinoko_sqrat_trim_stack(vm, -1);
    top(vm, base + 1, "negative trim must not consume caller values");
#if INTPTR_MAX > INT32_MAX
    kinoko_sqrat_trim_stack(vm, intptr_t{1} << 32);
    top(vm, base + 1, "wide trim base must not wrap to zero");
#endif
    kinoko_sqrat_trim_stack(vm, base);
    top(vm, base, "trim pops excess");
}
void setters(HSQUIRRELVM vm) {
    Top restore(vm); const auto base = sq_gettop(vm);
    Pair root(vm); sq_pushroottable(vm); root.capture();
    require(kinoko_sqrat_bind_int(vm, root.data(), "bridge_i", -123), "set integer");
    require(kinoko_sqrat_bind_bool(vm, root.data(), "bridge_b", 7), "set true");
    require(kinoko_sqrat_bind_string(vm, root.data(), "bridge_s", nullptr), "null text becomes empty string");
    require(kinoko_sqrat_raw_set_int(vm, root.data(), "bridge_i", 51), "raw integer");
    require(kinoko_sqrat_raw_set_float(vm, root.data(), "bridge_f", -1.25f), "raw float");
    require(kinoko_sqrat_raw_set_bool(vm, root.data(), "bridge_b", 0), "raw false");
    require(kinoko_sqrat_raw_set_string(vm, root.data(), "bridge_s", "hello"), "raw string");
    evaluate(vm, "if (bridge_i != 51 || bridge_f != -1.25 || bridge_b || bridge_s != \"hello\") throw \"setters\";");
    Pair instance(vm);
    evaluate(vm, "bridge_reads <- 0;\nclass BridgeClass { value = 0; function _get(k) { ::bridge_reads++; return 77; } }\nreturn BridgeClass();", &instance);
    require(kinoko_sqrat_raw_set_int(vm, instance.data(), "value", 7), "raw instance existing field");
    require(!kinoko_sqrat_raw_set_int(vm, instance.data(), "missing", 1), "raw instance unknown field fails");
    // 2.2.2 sq_newslot on an instance returns SQ_OK without publishing a slot.
    // The old diagnostic readback triggered _get even though the setter did not.
    require(kinoko_sqrat_bind_int(vm, instance.data(), "pl", 42), "preserve instance newslot return");
    auto instance_object = borrowed(instance);
    const kinoko::act::RootClass rejected(vm, &instance_object, "NotAClassSlot");
    require(!rejected.valid() && !rejected.publish(), "do not cache a nonpublishing instance slot");
    instance.push();
    require(!kinoko::script::binding::bind_method(vm, "pl", static_cast<void*>(&instance_object), captured),
            "reject a method on an instance even when newslot would return success");
    top(vm, base + 1, "rejected method preserves receiver");
    sq_pop(vm, 1);
    evaluate(vm, "if (bridge_reads != 0) throw \"diagnostics invoked _get\";");
    require(kinoko_sqrat_set_pair(vm, root.data(), "bridge_instance", instance.data()), "publish instance");
    evaluate(vm, "if (bridge_instance.value != 7) throw \"raw field\";");
    Pair not_object(vm); sq_pushinteger(vm, 3); not_object.capture();
    require(!kinoko_sqrat_raw_set_string(vm, not_object.data(), "key", "text"), "wrong receiver fails");
    require(!kinoko_sqrat_set_native_closure(vm, root.data(), "bad", captured, not_object.data(), 2), "reject more captures than supplied");
    require(!kinoko_sqrat_set_native_closure(vm, root.data(), "bad", captured, nullptr, 1), "reject missing capture");
    top(vm, base, "all setter success and failure stacks restored");
}
int class_publications;
SQInteger observe_class(HSQUIRRELVM vm) {
    if (sq_gettype(vm, 3) != OT_CLASS) return sq_throwerror(vm, "expected class");
    sq_pushstring(vm, "Plain", -1);
    if (SQ_FAILED(sq_get(vm, 3)) || sq_gettype(vm, -1) != OT_NATIVECLOSURE)
        return sq_throwerror(vm, "class method missing on publication");
    sq_pop(vm, 1);
    ++class_publications;
    sq_push(vm, 2);
    sq_push(vm, 3);
    return SQ_SUCCEEDED(sq_rawset(vm, 1)) ? 0 : sq_throwerror(vm, "cannot store class");
}
void class_registration(HSQUIRRELVM vm) {
    using kinoko::act::publish_root_class;
    Top restore(vm);
    Pair table(vm), found(vm), output(vm);
    sq_newtable(vm);
    sq_newtable(vm);
    sq_pushstring(vm, "_newslot", -1);
    sq_newclosure(vm, observe_class, 0);
    require(SQ_SUCCEEDED(sq_newslot(vm, -3, SQFalse)), "install publication observer");
    require(SQ_SUCCEEDED(sq_setdelegate(vm, -2)), "observe new classes");
    table.capture();
    auto root = borrowed(table);
    sq_pushinteger(vm, 47);
    const auto base = sq_gettop(vm);
    class_publications = 0;
    HSQOBJECT retained{};
    const auto fail = [&](const int32_t* klass) {
        retained = kinoko::script::pair::read(klass);
        sq_addref(vm, &retained);
        return kinoko_sqrat_set_native_closure(vm, klass, "Broken", nullptr, nullptr, 0);
    };
    require(!publish_root_class(vm, &root, "Example", output.data(), fail) && sq_isnull(output.get()),
        "failed method leaves no output class");
    top(vm, base, "unpublished class leaves prior stack entries intact");
    require(sq_release(vm, &retained) == SQTrue, "failed registration dropped its external reference");
    require(!class_publications && !kinoko_sqrat_get(&root, "Example", found.data()),
        "failed class is absent from receiver");

    const auto define = [vm](const int32_t* klass) {
        return kinoko_sqrat_set_native_closure(vm, klass, "Plain", plain, nullptr, 0);
    };
    require(publish_root_class(vm, &root, "Example", output.data(), define) && class_publications == 1,
        "retry publishes only after all methods are visible");
    require(kinoko_sqrat_get(&root, "Example", found.data()) &&
        output.get()._unVal.pClass == found.get()._unVal.pClass, "new class remains rooted");
    kinoko_sqrat_release_pair(vm, output.data());
    require(publish_root_class(vm, &root, "Example", output.data(), fail) && class_publications == 1 &&
        output.get()._unVal.pClass == found.get()._unVal.pClass, "reuse the class without installing methods again");
    top(vm, base, "new and reused classes balance the stack");
    require(get_integer(vm) == 47, "class registration preserves caller values");
}
void delegates(HSQUIRRELVM vm) {
    Top restore(vm); const auto base = sq_gettop(vm);
    Pair first(vm), second(vm), null(vm), wrong(vm), result(vm), userdata(vm);
    require(kinoko_sqrat_new_table(vm, first.data()), "first delegate table");
    require(kinoko_sqrat_new_table(vm, second.data()), "second delegate table");
    kinoko_sqrat_bind_int(vm, second.data(), "inherited", 246);
    require(kinoko_sqrat_set_delegate(vm, first.data(), second.data()), "table delegate source method");
    auto object = borrowed(first);
    require(kinoko_sqrat_get(&object, "inherited", result.data()), "inherited lookup");
    require(result.get()._type == OT_INTEGER && result.get()._unVal.nInteger == 246, "delegate value");
    sq_throwerror(vm, "unchanged-error");
    require(!kinoko_sqrat_set_delegate(vm, second.data(), first.data()), "reject delegate cycle");
    sq_getlasterror(vm); require(get_string(vm) == "unchanged-error", "cycle rejection preserves last error"); sq_pop(vm, 1);
    sq_pushinteger(vm, 1); wrong.capture();
    require(!kinoko_sqrat_set_delegate(vm, first.data(), wrong.data()), "wrong delegate type");
    require(!kinoko_sqrat_set_delegate(vm, wrong.data(), second.data()), "wrong receiver type");
    sq_newuserdata(vm, 4); userdata.capture();
    require(kinoko_sqrat_set_delegate(vm, userdata.data(), second.data()), "userdata delegate source method");
    require(kinoko_sqrat_set_delegate(vm, first.data(), null.data()), "clear table delegate");
    require(kinoko_sqrat_set_delegate(vm, userdata.data(), null.data()), "clear userdata delegate");
    top(vm, base, "delegate paths balance stack");
}
void closures(HSQUIRRELVM vm) {
    Top restore(vm); const auto base = sq_gettop(vm);
    Pair root(vm), capture(vm); sq_pushroottable(vm); root.capture();
    sq_pushinteger(vm, 40); capture.capture();
    require(kinoko_sqrat_set_native_closure(vm, root.data(), "bridge_capture", captured, capture.data(), 1), "register one captured pair");
    require(kinoko_sqrat_set_native_closure(vm, root.data(), "bridge_plain", plain, nullptr, 0), "register no captures");
    require(kinoko_sqrat_set_offset_closure(vm, root.data(), "bridge_offset", 30, reinterpret_cast<void*>(captured)), "register offset userdata");
    auto object = borrowed(root);
    std::array<unsigned char, 8> source{}; store<int32_t>(source.data() + 1, 70);
    require(kinoko_sqrat_bind_object_function(&object, "bridge_registered", source.data() + 1, 4, reinterpret_cast<void*>(captured), 0x100) == vm, "registration returns VM and masks static byte");
    evaluate(vm, "if (bridge_capture(2) != 42 || bridge_plain() != 99 || bridge_offset(12) != 42 || bridge_registered(3) != 73) throw \"closures\";");
    const auto before = capture_calls;
    Pair child(vm); sq_newthread(vm, 16); child.capture();
    HSQUIRRELVM thread = child.get()._unVal.pThread;
    evaluate(thread, "if (bridge_capture(2) != 42) throw \"child\";");
    require(capture_calls == before + 1, "child VM executes registered callback");
    Pair klass(vm);
    evaluate(vm, "return class {};", &klass);
    auto class_object = borrowed(klass);
    require(kinoko_sqrat_bind_object_function(&class_object, "static_capture", source.data() + 1, 4, reinterpret_cast<void*>(captured), 0x101) == vm, "class static flag byte");
    require(kinoko_sqrat_set_pair(vm, root.data(), "BridgeStatic", klass.data()), "publish static class");
    evaluate(vm, "if (BridgeStatic.static_capture(2) != 72) throw \"static slot\";");
    top(vm, base, "closure registration stack");
}
void callback(HSQUIRRELVM vm) {
    Top restore(vm); const auto base = sq_gettop(vm);
    Pair environment(vm), closure(vm), failing(vm);
    sq_pushroottable(vm); environment.capture();
    require(SQ_SUCCEEDED(sq_compilebuffer(vm, "bridge_callback <- 123;", static_cast<SQInteger>(std::strlen("bridge_callback <- 123;")), "callback", SQFalse)), "compile callback");
    closure.capture();
    kinoko::act::ActCallbackRecord record{vm, environment.words, closure.words};
    require(kinoko_sqrat_invoke_callback(&record) == SQ_OK, "call helper returns stable success");
    top(vm, base, "successful callback stack");
    evaluate(vm, "if (bridge_callback != 123) throw \"callback env\";");
    const char* script = "throw \"callback-failure\";";
    require(SQ_SUCCEEDED(sq_compilebuffer(vm, script, static_cast<SQInteger>(std::strlen(script)), "failure", SQFalse)), "compile failing callback"); failing.capture();
    record.closure = failing.words;
    sq_newclosure(vm, handler, 0); sq_seterrorhandler(vm);
    const int errors = error_handler_calls;
    kinoko_sqrat_trace_enabled = 0;
    require(kinoko_sqrat_invoke_callback(&record) == SQ_OK, "Sqrat intentionally ignores script failure");
    require(error_handler_calls == errors, "zero error handler flag");
    sq_getlasterror(vm); require(get_string(vm) == "callback-failure", "failed callback preserves source error"); sq_pop(vm, 1);
    kinoko_sqrat_trace_enabled = 1; kinoko_sqrat_invoke_callback(&record); kinoko_sqrat_trace_enabled = 0;
    require(error_handler_calls == errors + 1, "original handler flag honored");
    require(kinoko_sqrat_invoke_callback(nullptr) == -1, "null callback guard");
    top(vm, base, "failure callback stack");
    sq_pushnull(vm); sq_seterrorhandler(vm);
}
}
int main() {
    try {
        bridge_test::Machine machine;
        for (int repeat = 0; repeat < 8; ++repeat) {
            virtual_entries(machine.get());
            ownership(machine.get()); setters(machine.get()); delegates(machine.get());
            class_registration(machine.get());
            closures(machine.get()); callback(machine.get());
            // Source Function must use the child's actual VM and restore the
            // outer receiver even on the error-handler path.
            Pair child(machine.get()); sq_newthread(machine.get(), 32); child.capture();
            const auto previous_receiver = receiver;
            callback(child.get()._unVal.pThread);
            require(receiver == previous_receiver, "child Function restores outer receiver");
        }
        std::puts("Sqrat source object/registration/callback contracts passed (8 repetitions)");
    } catch (const std::exception& e) { std::fprintf(stderr, "%s\n", e.what()); return 1; }
}
