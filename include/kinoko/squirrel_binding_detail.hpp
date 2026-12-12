#pragma once

#include "kinoko/squirrel_binding.h"
#include "kinoko/squirrel_host_compat.h"
#include "kinoko/squirrel_vm_bootstrap.h"
#include "kinoko/squirrel_host_object.hpp"
#include "kinoko/squirrel_variable_record.hpp"
#include <type_traits>

extern "C" { extern struct SQVM *kinoko_primary_vm; }

namespace kinoko::script::binding {

struct ClassBindingStorage {
    SQVM* vm;
    const char* name;
    ObjectStorage klass;
    const char* parent;
    ObjectStorage members;
    ObjectStorage methods;
};
static_assert(offsetof(ClassBindingStorage,klass)==2*sizeof(void*));
static_assert(offsetof(ClassBindingStorage,members)==3*sizeof(void*)+sizeof(ObjectStorage));
static_assert(offsetof(ClassBindingStorage,methods)==3*sizeof(void*)+2*sizeof(ObjectStorage));
#if INTPTR_MAX == INT32_MAX
static_assert(sizeof(ClassBindingStorage)==48);
#endif

// Read/write all recovered records through memcpy; callers can be unaligned.
struct Method { void* function; int32_t receiver_offset; };
static_assert(offsetof(Method,receiver_offset)==sizeof(void*));

template<class T> T load(const void* data) noexcept {
    T result;
    std::memcpy(&result, data, sizeof(result));
    return result;
}
#if INTPTR_MAX == INT32_MAX
template<class T> T load(int32_t data) noexcept { return load<T>(pointer(data)); }
#endif
template<class T> void store(void* data, const T& value) noexcept {
    std::memcpy(data, &value, sizeof(value));
}
#if INTPTR_MAX == INT32_MAX
template<class T> void store(int32_t data, const T& value) noexcept {
    store(pointer(data), value);
}
#endif
// The receiver is on top. Plain functions capture a pointer, while member
// wrappers also expect the receiver adjustment in a native-width Method.
template<class Payload>
bool bind_method(HSQUIRRELVM vm, const char* name, const Payload& payload,
                 SQFUNCTION wrapper, SQBool static_slot = SQFalse) {
    static_assert(std::is_same_v<Payload, void*> || std::is_same_v<Payload, Method>);
    if (!vm || !name || !wrapper || sq_gettop(vm) == 0) return false;
    const auto type = sq_gettype(vm, -1);
    if (type != OT_TABLE && type != OT_CLASS) return false;
    StackTop stack(vm);
    sq_pushstring(vm, name, -1);
    auto* data = sq_newuserdata(vm, sizeof(payload));
    if (!data) return false;
    store(data, payload);
    sq_newclosure(vm, wrapper, 1);
    return SQ_SUCCEEDED(sq_newslot(vm, -3, static_slot));
}

inline HSQUIRRELVM current_vm() noexcept { return kinoko_primary_vm; }
inline int32_t add_address(int32_t base, int32_t offset) noexcept {
    return static_cast<int32_t>(static_cast<uint32_t>(base) + static_cast<uint32_t>(offset));
}
inline bool valid_index(HSQUIRRELVM vm, SQInteger index) noexcept {
    if (!vm || index == 0) return false;
    const auto top = sq_gettop(vm);
    return index > 0 ? index <= top : index >= -top;
}
inline std::array<char, 258> variable_key(const char* name) noexcept {
    return upstream::sqplus_variable_key(name);
}

// A scoped EXTERNAL reference for locally owned SquirrelObject temporaries.
// It cannot be used for by-value parameters whose ownership passes to a
// native callee (see kinoko_sqplus_object_method).
class Object final {
public:
    explicit Object(HSQUIRRELVM vm) : vm_(vm) {
        view().initialize(kinoko_squirrel_object_vtable());
    }
    ~Object() { view().release(vm_); }
    Object(const Object&) = delete;
    Object& operator=(const Object&) = delete;
    ObjectView view() noexcept { return ObjectView(&storage_); }
    void *data() noexcept { return &storage_; }
    void* location() noexcept { return data(); }
private:
    HSQUIRRELVM vm_;
    ObjectStorage storage_{};
};

inline bool get_slot(HSQUIRRELVM vm, ObjectView object, const char* key, ObjectView output) {
    StackTop stack(vm);
    object.push(vm); sq_pushstring(vm, key, -1);
    if (SQ_FAILED(sq_get(vm, -2))) return false;
    output.capture(vm, -1);
    return true;
}
inline void raw_store(HSQUIRRELVM vm, ObjectView object, const char* key, ObjectView value) {
    upstream::sqplus_raw_set(vm, object.value(), key, value.value());
}
inline bool has_slot(HSQUIRRELVM vm, ObjectView object, const char* key) {
    return upstream::sqplus_exists(vm, object.value(), key);
}
inline void new_table(HSQUIRRELVM vm, ObjectView output) {
    StackTop stack(vm);
    const auto value = upstream::sqplus_new_table(vm);
    // Transfer the factory's one external ref. During the old-value release,
    // retain the same stack root and external count as AttachToStackObject.
    sq_pushobject(vm, value);
    output.release(vm);
    output.write(value);
}

} // namespace kinoko::script::binding
