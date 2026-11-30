#include "kinoko/act_method_dispatch.hpp"
#include "kinoko/act_host.h"
#include "kinoko/act_key_records.hpp"
#include "kinoko/legacy_method_entries.h"
#include <cstdlib>
#include <memory>

// Original 4265E0 copies the string and dispatches the layout's clone virtual.
// Trailing key padding is not assigned.
extern "C" KinokoActKey* __fastcall kinoko_method_clone_act_key(KinokoActKey* source, void*) {
    using namespace kinoko::act;
    if (!source) return nullptr;
    auto release=[](unsigned char* key) {
        if (!key) return;
        kinoko::legacy::StringView(KeyView(key).bytes(&KeyRecord::script_name)).destroy();
        std::free(key);
    };
    std::unique_ptr<unsigned char,decltype(release)> result(
        static_cast<unsigned char*>(std::calloc(1,sizeof(KeyRecord))),release);
    if (!result) return nullptr;
    const KeyView input(source), output(result.get());
    output.set(&KeyRecord::methods,kinoko_act_host_symbols()->key_vtable);
    output.view(&KeyRecord::script_name).set(&kinoko::legacy::StringRecord::capacity,kinoko::legacy::StringView::inline_capacity);
    const kinoko::legacy::StringView input_name(input.bytes(&KeyRecord::script_name));
    const kinoko::legacy::StringView output_name(output.bytes(&KeyRecord::script_name));
    output_name.assign(input_name.data(),input_name.length());
    if (output_name.length()!=input_name.length()) return nullptr;
    if (auto* layout=input.get(&KeyRecord::layout)) {
        auto* copy = LayoutMethods(layout).clone();
        if (!copy) return nullptr; // Reject the key so layer/document cloning can unwind.
        output.set(&KeyRecord::layout, copy);
    }
    return reinterpret_cast<KinokoActKey*>(result.release());
}
