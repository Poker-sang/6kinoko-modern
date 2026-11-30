#include "kinoko/act_host.h"
#include "kinoko/act_key_records.hpp"
#include "kinoko/act_runtime.h"
#include "kinoko/legacy_method_entries.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>

namespace {
using namespace kinoko::act;
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
struct LayoutFixture { const void* methods; uint32_t marker; };
const std::array<const void*, 6> key_methods{};
LayoutFixture original_layout{}, copied_layout{};
int layout_calls = 0;
bool fail_layout = false;
KinokoActLayout* __fastcall clone_layout(KinokoActLayout* receiver, void*) {
    require(receiver == reinterpret_cast<KinokoActLayout*>(&original_layout),
        "clone dispatch uses the original layout receiver");
    ++layout_calls;
    return fail_layout ? nullptr : reinterpret_cast<KinokoActLayout*>(&copied_layout);
}
void release_key(KinokoActKey* value) {
    if (!value) return;
    // The layouts are borrowed test sentinels; the real clone owns its filename.
    kinoko::legacy::StringView(KeyView(value).bytes(&KeyRecord::script_name)).destroy();
    std::free(value);
}
using OwnedKey = std::unique_ptr<KinokoActKey, decltype(&release_key)>;
}
extern "C" const KinokoActHostSymbols* kinoko_act_host_symbols() {
    static const KinokoActHostSymbols host = [] {
        KinokoActHostSymbols value{};
        value.key_vtable = key_methods.data();
        return value;
    }();
    return &host;
}
int main() {
    try {
        std::array<const void*, 6> layout_methods{};
        layout_methods[5] = reinterpret_cast<const void*>(&clone_layout);
        original_layout = {layout_methods.data(), 0x12345678};
        copied_layout = {layout_methods.data(), 0x87654321};
        KeyRecord source{};
        source.methods = key_methods.data();
        source.script_name.capacity = kinoko::legacy::StringView::inline_capacity;
        const char name[] = "layout clone failure preserves the source script";
        kinoko::legacy::StringView(&source.script_name).assign(name, sizeof(name) - 1);
        // Stack source owns only its string, not either layout sentinel.
        struct SourceName {
            KeyRecord& value;
            ~SourceName() { kinoko::legacy::StringView(&value.script_name).destroy(); }
        } cleanup{source};
        auto* receiver = reinterpret_cast<KinokoActKey*>(&source);
        require(kinoko_method_clone_act_key(nullptr, nullptr) == nullptr, "null key remains null");
        {
            OwnedKey copy(kinoko_method_clone_act_key(receiver, nullptr), release_key);
            require(copy && !KeyView(copy.get()).get(&KeyRecord::layout) && layout_calls == 0,
                "a source without a layout is a valid clone");
        }
        source.layout = reinterpret_cast<KinokoActLayout*>(&original_layout);
        std::array<unsigned char, sizeof(source)> before{};
        std::memcpy(before.data(), &source, before.size());
        fail_layout = true;
        OwnedKey rejected(kinoko_method_clone_act_key(receiver, nullptr), release_key);
        require(!rejected && layout_calls == 1, "a failed layout clone rejects the owning key");
        require(std::memcmp(before.data(), &source, before.size()) == 0 &&
            original_layout.marker == 0x12345678 &&
            std::strcmp(kinoko::legacy::StringView(&source.script_name).data(), name) == 0,
            "failed cloning preserves the source and its owned filename");
        fail_layout = false;
        OwnedKey copy(kinoko_method_clone_act_key(receiver, nullptr), release_key);
        require(copy && layout_calls == 2, "the same source remains usable on retry");
        const KeyView output(copy.get());
        require(output.get(&KeyRecord::methods) == key_methods.data() &&
            output.get(&KeyRecord::layout) == reinterpret_cast<KinokoActLayout*>(&copied_layout),
            "successful key owns the cloned layout and constructor methods");
        const kinoko::legacy::StringView copied_name(output.bytes(&KeyRecord::script_name));
        require(std::strcmp(copied_name.data(), name) == 0 &&
            copied_name.data() != kinoko::legacy::StringView(&source.script_name).data(),
            "successful key independently owns its filename");
        std::puts("ACT key clone contract passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "ACT key clone contract: %s\n", error.what());
        return 1;
    }
}
