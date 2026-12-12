#include "kinoko/squirrel_binding_detail.hpp"
#include "kinoko/legacy_abi.h"
#include <cstdio>
#include <string>
#include <utility>

namespace {
using namespace kinoko::script;
using namespace kinoko::script::binding;

int32_t bind_variable(void* object, int32_t* instance_type, intptr_t offset,
                      const char* name, int32_t flags, int32_t category, int32_t size) {
    auto* payload = kinoko_sqplus_create_variable(object, name);
    // Existing slots are never overwritten with replacement userdata. A wrong
    // type/short payload is an invalid binding, not permission to corrupt it.
    if (!payload) return 0;
    Variable info{};
    if (!kinoko_sqplus_initialize_variable(&info, offset, category, instance_type,
        kinoko_native_binding_type(category), size, flags)) return 0;
    store(payload, info);
    return kinoko_sqplus_install_variable_handlers(object);
}
} // namespace

extern "C" void * kinoko_sqplus_new_string(void * output, const char * text) {
    auto* vm = current_vm();
    ObjectView result(output);
    result.initialize(kinoko_squirrel_object_vtable());
    result.write(upstream::sqplus_new_string(vm, static_cast<const char *>(text)));
    return output;
}

extern "C" void * kinoko_sqplus_bind_function(void * output, void * native, const char * name, const char * mask_address) {
    auto* vm = current_vm();
    ObjectView result(output);
    result.initialize(kinoko_squirrel_object_vtable());
    const bool bound = upstream::sqplus_bind_function(vm,
        reinterpret_cast<SQFUNCTION>(native), static_cast<const char *>(name),
        static_cast<const char *>(mask_address), [](void* storage, HSQOBJECT value) {
            ObjectView(storage).write(value);
        }, output);
    if (!bound) {
        result.release(vm); result.reset();
        return 0;
    }
    return output;
}

extern "C" void * kinoko_sqplus_bind_object_function(void* output, void * object, void * native, const char* name, const char* mask) {
    auto* vm = current_vm();
    ObjectView(object).push(vm);
    auto* result = kinoko_sqplus_bind_function(output, native, name, mask);
    sq_pop(vm, 1);
    return result;
}

extern "C" int32_t kinoko_sqplus_create_class(struct SQVM * vm_address, void * output, int32_t* type, const char * name, const char * parent) {
    auto* vm = static_cast<SQVM *>(vm_address);
    StackTop stack(vm);
    ObjectView result(output);
    auto value = result.value();
    const bool created = upstream::sqplus_create_class(vm, value, type,
        static_cast<const char *>(name), static_cast<const char *>(parent));
    result.write(value);
    // The original reports successful class creation, not newslot's status.
    return created;
}

extern "C" int32_t kinoko_sqplus_install_variable_handlers(void * object) {
    upstream::sqplus_variable_handlers(current_vm(), ObjectView(object).value(),
        reinterpret_cast<SQFUNCTION>(&kinoko_sqplus_instance_set), reinterpret_cast<SQFUNCTION>(&kinoko_sqplus_instance_get));
    return 1;
}

extern "C" void* kinoko_sqplus_setup_hierarchy(void* root_object) {
    const ObjectView root(root_object);
    const auto value = root.value();
    root.reset(); // transfer this by-value argument's owned reference
    upstream::sqplus_setup_hierarchy(current_vm(), value);
    return root.payload_data();
}

extern "C" void * kinoko_sqplus_create_variable(void * object, const char * name_address) {
    return upstream::sqplus_create_variable(current_vm(), ObjectView(object).value(), name_address);
}

extern "C" void* kinoko_sqplus_initialize_variable(void* output, intptr_t offset, int32_t category, void* instance_type, void* value_type, int32_t size, int32_t flags) {
    if (!output || !current_vm()) return nullptr;
    const auto* root = kinoko_sqplus_root_object();
    if (!root) return nullptr;
    const Variable info{offset, category, instance_type, value_type,
        static_cast<uint16_t>(size), static_cast<uint16_t>(flags)};
    upstream::sqplus_variable_metadata(current_vm(), ObjectView(root).value(), info, output);
    return output;
}

extern "C" int32_t kinoko_sqplus_bind_integer(void* object, int32_t* type,
                                    intptr_t offset, const char* name, int32_t flags) {
    return bind_variable(object, type, offset, name, flags, 0, 4);
}
extern "C" int32_t kinoko_sqplus_bind_float(void* object, int32_t* type,
                                    intptr_t offset, const char* name, int32_t flags) {
    return bind_variable(object, type, offset, name, flags, 2, 4);
}
extern "C" int32_t kinoko_sqplus_bind_boolean(void* object, int32_t* type,
                                    intptr_t offset, const char* name, int32_t flags) {
    return bind_variable(object, type, offset, name, flags, 3, 1);
}

extern "C" void* kinoko_sqplus_create_actor_class(void* output, SQVM* vm, const char* name, const char* parent) {
    StackTop stack(vm);
    ObjectView result(output);
    result.initialize(kinoko_squirrel_object_vtable());
    if (kinoko_sqplus_create_class(vm, output, kinoko_native_binding_type(-1), name, parent)) {
        ObjectStorage copy{};
        ObjectView copy_view(&copy);
        copy_view.initialize(kinoko_squirrel_object_vtable());
        copy_view.assign(vm, result.value());
        kinoko_sqplus_setup_hierarchy(&copy);
    }
    return output;
}

extern "C" void * kinoko_sqplus_construct_class_binding(void * output, const char* name, const char * parent) {
    if (!output) return 0;
    auto* vm = current_vm();
    const kinoko::native::RecordView<ClassBindingStorage> state(output);
    state.set(&ClassBindingStorage::vm, vm);
    state.set(&ClassBindingStorage::name, name);
    state.set(&ClassBindingStorage::parent, parent);
    ObjectView klass(state.bytes(&ClassBindingStorage::klass));
    ObjectView members(state.bytes(&ClassBindingStorage::members));
    ObjectView methods(state.bytes(&ClassBindingStorage::methods));
    for (auto view : {klass, members, methods}) view.initialize(kinoko_squirrel_object_vtable());
    new_table(vm, members); new_table(vm, methods);
    Object temporary(vm);
    kinoko_sqplus_create_actor_class(temporary.data(), vm, name, parent);
    klass.assign(vm, temporary.view().value());
    return output;
}

extern "C" void* kinoko_sqplus_define_actor_class(void* output, const char* name, const char* parent) {
    if (!output) return nullptr;
    ClassBindingStorage state{};
    kinoko_sqplus_construct_class_binding(&state, name, parent);
    auto* vm = current_vm();
    ObjectView(output).assign(vm, ObjectView(&state.klass).value());
    for (auto* object : {&state.klass, &state.members, &state.methods}) ObjectView(object).release(vm);
    return output;
}

extern "C" int32_t kinoko_sqplus_register_actor_method(SQVM* vm, const void* object, const char* name,
    void* native, SQFUNCTION wrapper, int32_t slot_flags) {
    if (!vm || !object || !native) return 0;
    StackTop stack(vm);
    ObjectView(object).push(vm);
    return bind_method(vm, name, Method{native, 0}, wrapper, slot_flags);
}
