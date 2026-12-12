#pragma once
#include "kinoko/act_layer_storage.hpp"
#include "kinoko/sqrat_object_bridge.h"
#include "kinoko/squirrel_pair.hpp"

namespace kinoko::act {
// A local Sqrat wrapper owns one root reference for the duration of a call.
class ScriptRoot final {
public:
    explicit ScriptRoot(SQVM* vm) { kinoko_sqrat_root_construct(&object_, vm); }
    ScriptRoot(const ScriptRoot&) = delete;
    ScriptRoot& operator=(const ScriptRoot&) = delete;
    ~ScriptRoot() {
        if (object_.vm) kinoko_sqrat_object_release(&object_);
    }

    explicit operator bool() const noexcept { return object_.vm && object_.value[0] == OT_TABLE; }
    LayerObjectRecord* get() noexcept { return &object_; }

private:
    LayerObjectRecord object_{};
};

// Both lookup and creation acquire an external reference. A new class also
// stays on the VM stack while its members are installed, before publication.
class RootClass final {
public:
    RootClass(SQVM* vm, void* root, const char* name)
        : vm_(vm), name_(name), base_(vm ? sq_gettop(vm) : 0) {
        if (!vm || !root || !name) return;
        const LayerObjectView object(root);
        if (!object.get(&LayerObjectRecord::vm)) return;
        receiver_ = object.get(&LayerObjectRecord::value);
        const auto receiver = script::pair::read(receiver_.data());
        // In Squirrel 2.2.2 newslot can succeed without writing on other types.
        if ((receiver._type != OT_TABLE && receiver._type != OT_CLASS) || !script::data_bits(receiver))
            return;
        if (kinoko_sqrat_get(root, name, value_.data()) && valid()) {
            existing_ = true;
            return;
        }
        kinoko_sqrat_release_pair(vm, value_.data());
        if (!kinoko_sqrat_new_class(vm, value_.data()) || sq_gettop(vm) <= base_)
            kinoko_sqrat_release_pair(vm, value_.data());
    }

    RootClass(const RootClass&) = delete;
    RootClass& operator=(const RootClass&) = delete;
    ~RootClass() {
        kinoko_sqrat_release_pair(vm_, value_.data());
        kinoko_sqrat_trim_stack(vm_, base_);
    }

    const int32_t* data() const noexcept { return value_.data(); }
    bool existing() const noexcept { return existing_; }
    bool valid() const noexcept {
        const auto value = script::pair::read(data());
        return value._type == OT_CLASS && script::data_bits(value);
    }
    bool publish() const {
        return valid() && (existing_ || kinoko_sqrat_set_pair(vm_, receiver_.data(), name_, data()));
    }

private:
    SQVM* vm_;
    const char* name_;
    SQInteger base_;
    ScriptValueStorage receiver_{};
    ScriptValueStorage value_{static_cast<int32_t>(OT_NULL)};
    bool existing_ = false;
};

// Output pairs start empty. The caller takes one external reference only
// after every member is installed and the root slot has accepted the class.
template<class Define>
bool publish_root_class(SQVM* vm, void* root, const char* name, int32_t* output, Define define) {
    if (!output) return false;
    script::pair::reset(output);
    const RootClass klass(vm, root, name);
    if (!klass.valid() || (!klass.existing() && !define(klass.data())) || !klass.publish())
        return false;
    kinoko_sqrat_assign_pair(vm, output, klass.data());
    return true;
}
}
