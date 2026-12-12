#pragma once
#include "kinoko/owned_script_object.h"
#include "kinoko/squirrel_host_compat.h"

namespace kinoko::script {
// A local SqPlus external reference. Only transfer() hands ownership to a
// consuming by-value entry point. The host destroy path also records diagnostics.
class LocalObject final {
public:
    LocalObject() { kinoko_sqplus_object_initialize(&words_); }
    explicit LocalObject(const void* source) { kinoko_sqplus_object_copy_construct(&words_, source); }
    ~LocalObject() { kinoko_sqplus_object_destroy(&words_); }
    LocalObject(const LocalObject&) = delete;
    LocalObject& operator=(const LocalObject&) = delete;

    KinokoOwnedObjectWords* data() noexcept { return &words_; }
    KinokoOwnedObjectWords transfer() {
        const auto result = words_;
        kinoko_sqplus_object_initialize(&words_);
        return result;
    }

private:
    KinokoOwnedObjectWords words_{};
};
}
