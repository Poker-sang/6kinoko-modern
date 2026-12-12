#include "kinoko/runtime_util.hpp"
#include "kinoko/owned_script_object.h"
#include "kinoko/script_callbacks.h"
#include "kinoko/script_diagnostics.hpp"
#include "kinoko/actor_records.hpp"
#include "kinoko/squirrel_host_object.hpp"
#include "kinoko/squirrel_host_compat.h"
#include "kinoko/squirrel_vm_bootstrap.h"
#include "kinoko/squirrel_source_runtime.h"

extern "C" {
extern SQVM *kinoko_primary_vm;
extern int32_t kinoko_actor_user_key_storage[];
extern int32_t kinoko_actor_step_key_storage[];
extern int32_t kinoko_actor_class_storage[];
void kinoko_trace_i32(const char *, int32_t);
}
namespace {
using namespace kinoko::script;
// These legacy entry points return the low word of the payload pointer, not a VM status.
int32_t legacy_result(const void* payload) {
    return static_cast<int32_t>(reinterpret_cast<uintptr_t>(payload));
}
using CallbackView = kinoko::native::RecordView<KinokoScriptCallback>;
using namespace kinoko::actor;
static_assert(sizeof(KinokoScriptCallback)==sizeof(void*)+2*sizeof(KinokoOwnedObjectWords));
static_assert(offsetof(KinokoScriptCallback,environment)==sizeof(void*));
static_assert(offsetof(KinokoScriptCallback,closure)==sizeof(void*)+sizeof(KinokoOwnedObjectWords));
static_assert(offsetof(ActorRecord,update_environment)==offsetof(ActorRecord,update_vm)+offsetof(KinokoScriptCallback,environment));
static_assert(offsetof(ActorRecord,update_function)==offsetof(ActorRecord,update_vm)+offsetof(KinokoScriptCallback,closure));
static_assert(offsetof(ActorRecord,collision_function)==offsetof(ActorRecord,collision_vm)+offsetof(KinokoScriptCallback,closure));
KinokoScriptCallback *update(KinokoActor *actor) {
    return reinterpret_cast<KinokoScriptCallback *>(ActorView(actor).bytes(&ActorRecord::update_vm));
}
KinokoScriptCallback *collision(KinokoActor *actor) {
    return reinterpret_cast<KinokoScriptCallback *>(ActorView(actor).bytes(&ActorRecord::collision_vm));
}
class LocalObject {
    KinokoOwnedObjectWords value_{};
    bool released_ = false;
public:
    LocalObject() = default;
    explicit LocalObject(const void *source) { copy_from(source); }
    explicit LocalObject(KinokoOwnedObjectWords value) : value_(value) {}
    LocalObject(const LocalObject&) = delete;
    LocalObject& operator=(const LocalObject&) = delete;
    ~LocalObject() { if (!released_) kinoko_sqplus_object_destroy(&value_); }
    const void *data() const { return &value_; }
    void copy_from(const void* source) { kinoko_sqplus_object_copy_construct(&value_, source); }
    int32_t release() {
        released_ = true;
        return legacy_result(kinoko_sqplus_object_destroy(&value_));
    }
};
void assign(KinokoScriptCallback *destination,SQVM *vm,const void *environment,const void *closure) {
    const CallbackView view(destination);
    view.set(&KinokoScriptCallback::vm,vm);
    kinoko_sqplus_object_assign(view.bytes(&KinokoScriptCallback::environment), environment);
    kinoko_sqplus_object_assign(view.bytes(&KinokoScriptCallback::closure), closure);
}
void bind(KinokoScriptCallback *destination,const void *environment,const void *closure) {
    LocalObject saved_environment(environment), saved_function(closure);
    assign(destination, kinoko_primary_vm, saved_environment.data(), saved_function.data());
}
}
extern "C" KinokoScriptCallback *kinoko_script_callback_construct(KinokoScriptCallback *callback,const char *name) {
    if (!callback) return nullptr;
    const CallbackView view(callback);
    view.set(&KinokoScriptCallback::vm, kinoko_primary_vm);
    auto* environment = view.bytes(&KinokoScriptCallback::environment);
    auto* closure = view.bytes(&KinokoScriptCallback::closure);
    kinoko_sqplus_object_initialize(environment);
    kinoko_sqplus_object_initialize(closure);
    const auto* root = kinoko_sqplus_root_object();
    if (!root) return nullptr;
    kinoko_sqplus_object_assign(environment, root);
    // Keep the established null-name compatibility path (zero words), including
    // its external-reference cleanup. Named lookup uses the original root.
    KinokoOwnedObjectWords temporary{};
    if (name) kinoko_sqplus_object_get_value(environment, &temporary, name);
    kinoko_sqplus_object_assign(closure, &temporary);
    kinoko_sqplus_object_destroy(&temporary);
    return callback;
}
extern "C" void kinoko_script_callback_clear(KinokoScriptCallback *callback) {
    KinokoScriptCallback empty{};
    kinoko_script_callback_construct(&empty,nullptr);
    assign(callback,empty.vm,&empty.environment,&empty.closure);
    kinoko_destroy_script_callback(&empty);
}
extern "C" int32_t kinoko_destroy_script_callback(KinokoScriptCallback *callback) {
    const CallbackView view(callback);
    kinoko_sqplus_object_destroy(view.bytes(&KinokoScriptCallback::closure));
    return legacy_result(kinoko_sqplus_object_destroy(view.bytes(&KinokoScriptCallback::environment)));
}
extern "C" int32_t kinoko_actor_step_callback(KinokoActor *actor) {
    auto *callback=update(actor);
    const auto result=kinoko_script_callback_invoke(callback);
    if (result<0) kinoko_script_callback_clear(callback);
    return result;
}
extern "C" int32_t kinoko_actor_clear_script(KinokoActor *actor) {
    const ActorView view(actor);
    auto *instance=view.bytes(&ActorRecord::script_object);
    if (ObjectView(instance).value()._type==OT_INSTANCE) {
        kinoko_script_callback_clear(update(actor));
        kinoko_script_callback_clear(collision(actor));
        KinokoOwnedObjectWords empty{};
        kinoko_sqplus_object_initialize(&empty);
        // 45FC7A/94 target the CLASS defaults, not the outgoing instance.
        kinoko_sqplus_object_raw_set_object(kinoko_actor_class_storage, kinoko_actor_step_key_storage, &empty);
        kinoko_sqplus_object_raw_set_object(kinoko_actor_class_storage, kinoko_actor_user_key_storage, &empty);
        kinoko_sqplus_object_destroy(&empty);
    }
    return legacy_result(kinoko_sqplus_object_reset(instance));
}
extern "C" int32_t __fastcall kinoko_actor_set_update_callback(KinokoActor *actor,void *,KinokoOwnedObjectWords object) {
    LocalObject incoming(object);
    bind(update(actor),ActorView(actor).bytes(&ActorRecord::script_object),incoming.data());
    return incoming.release();
}
extern "C" int32_t __fastcall kinoko_actor_set_collision_callback(KinokoActor *actor,void *,KinokoOwnedObjectWords object) {
    LocalObject incoming(object);
    {
        LocalObject environment, function;
        if (object.type==OT_CLOSURE) {
            environment.copy_from(ActorView(actor).bytes(&ActorRecord::script_object));
            function.copy_from(incoming.data());
            assign(collision(actor), kinoko_primary_vm, environment.data(), function.data());
        } else kinoko_script_callback_clear(collision(actor));
        // Preserve cleanup of both empty compatibility temporaries too.
    }
    return incoming.release();
}
extern "C" int32_t __fastcall kinoko_camera_set_update_callback(KinokoCamera *camera,void *,KinokoOwnedObjectWords object) {
    LocalObject incoming(object);
    if (!camera) return 0;
    kinoko_trace("4663c0:begin");
    kinoko_trace_i32("4663c0:this",diagnostic_address(camera));
    kinoko_trace_i32("4663c0:argument-type",diagnostic_address(object.vtable));
    kinoko_trace_i32("4663c0:argument-data",object.type);
    kinoko_trace_i32("4663c0:argument-aux",static_cast<int32_t>(object.value));
    const kinoko::camera::View view(camera);
    bind(reinterpret_cast<KinokoScriptCallback *>(view.bytes(&kinoko::camera::Record::update_vm)),
        view.bytes(&kinoko::camera::Record::script_object),incoming.data());
    incoming.release(); kinoko_trace("4663c0:end"); return 0;
}
extern "C" int32_t __fastcall kinoko_camera_update(KinokoCamera *camera,void *) {
    const kinoko::camera::View view(camera);
    const auto type=ObjectView(view.bytes(&kinoko::camera::Record::update_function)).value()._type;
    if (type!=OT_CLOSURE) return type;
    return kinoko_script_callback_invoke(reinterpret_cast<KinokoScriptCallback *>(view.bytes(&kinoko::camera::Record::update_vm)));
}

extern "C" void kinoko_actor_clear_failed_collision_callback(KinokoActor *actor) {
    KinokoOwnedObjectWords empty{};
    kinoko_sqplus_object_initialize(&empty);
    kinoko_actor_set_collision_callback(actor, nullptr, empty);
}
