#pragma once
#include "kinoko/memory_access.hpp"
#include "kinoko/legacy_string.hpp"
#include "kinoko/act_script_storage.hpp"
#include <array>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

namespace kinoko::act {
// 415B80/415EA0/415F60: callbacks and unknown words stay constructor-owned.
struct ScriptTextRecord {
    const void *vtable;
    std::array<ActCallbackRecord, 3> callbacks;
    kinoko::legacy::StringRecord file_name;
    uint32_t unknown88;
    char *buffer;
    int32_t size;
    uint8_t dirty, compiled;
    std::array<unsigned char, 2> padding;
};
using ScriptTextView = kinoko::native::RecordView<ScriptTextRecord>;
static_assert(sizeof(ScriptTextRecord)==sizeof(ScriptStorageRecord));
static_assert(offsetof(ScriptTextRecord,buffer)==offsetof(ScriptStorageRecord,bytes));
static_assert(offsetof(ScriptTextRecord,compiled)==offsetof(ScriptStorageRecord,compiled));
#if INTPTR_MAX == INT32_MAX
static_assert(sizeof(ScriptTextRecord) == 104);
static_assert(offsetof(ScriptTextRecord, file_name) == 64);
static_assert(offsetof(ScriptTextRecord, buffer) == 92);
static_assert(offsetof(ScriptTextRecord, size) == 96);
static_assert(offsetof(ScriptTextRecord, compiled) == 101);

#endif
// 416700 assignment used by 41ECA0. Never copies live callback records.
inline void assign_script_payload(ScriptTextView destination, ScriptTextView source) {
    const auto size = source.get(&ScriptTextRecord::size);
    const auto* bytes = source.get(&ScriptTextRecord::buffer);
    if (size < 0 || (size && !bytes)) throw std::invalid_argument("ACT script payload");
    kinoko::memory::Allocation<char> buffer(static_cast<char *>(std::calloc(size ? size : 1, 1)));
    if (!buffer) throw std::bad_alloc();
    if (size) std::memcpy(buffer.get(), bytes, static_cast<size_t>(size));
    const auto compiled = source.get(&ScriptTextRecord::compiled);
    const kinoko::legacy::StringView input(source.bytes(&ScriptTextRecord::file_name));
    kinoko::legacy::StringRecord name{{}, 0, kinoko::legacy::StringView::inline_capacity};
    const kinoko::legacy::StringView pending_name(&name);
    pending_name.assign(input.data(), input.length());
    // StringView preserves its old value on allocation failure. A fresh empty
    // record makes that failure detectable without changing the live filename.
    if (pending_name.length() != input.length()) {
        pending_name.destroy();
        throw std::bad_alloc();
    }
    // All fallible work is complete, including when source aliases destination.
    kinoko::legacy::StringView(destination.bytes(&ScriptTextRecord::file_name)).destroy();
    destination.set(&ScriptTextRecord::file_name, name);
    std::free(destination.get(&ScriptTextRecord::buffer));
    destination.set(&ScriptTextRecord::buffer, buffer.release());
    destination.set(&ScriptTextRecord::size, size);
    destination.set(&ScriptTextRecord::dirty, uint8_t{1});
    destination.set(&ScriptTextRecord::compiled, compiled);
}

// GetText(415EA0) followed by SetText(415F60), including ignoring GetText's
// E_FAIL for compiled input. SetText does not change the destination flag.
inline void copy_script_text(ScriptTextView destination, ScriptTextView source) {
    std::string text;
    if (source.get(&ScriptTextRecord::compiled)) {
        text = "/* This script is compiled. Can't read this. Don't edit this.*/";
    } else {
        const auto size = source.get(&ScriptTextRecord::size);
        const auto* bytes = source.get(&ScriptTextRecord::buffer);
        if (size < 0 || (size && !bytes)) throw std::invalid_argument("ACT script payload");
        // Archive payloads have an explicit extent and need not include a NUL.
        // Preserve GetText's first-NUL semantics without reading the next allocation.
        if (size) {
            const auto* end = static_cast<const char*>(std::memchr(bytes, 0, static_cast<size_t>(size)));
            text.assign(bytes, end ? static_cast<size_t>(end - bytes) : static_cast<size_t>(size));
        }
    }
    kinoko::memory::Allocation<char> buffer(static_cast<char *>(std::malloc(text.size() + 1)));
    if (!buffer) throw std::bad_alloc();
    std::memcpy(buffer.get(), text.c_str(), text.size() + 1);
    kinoko::legacy::StringView(destination.bytes(&ScriptTextRecord::file_name)).destroy();
    std::free(destination.get(&ScriptTextRecord::buffer));
    destination.set(&ScriptTextRecord::buffer, buffer.release());
    destination.set(&ScriptTextRecord::size, static_cast<int32_t>(text.size() + 1));
    destination.set(&ScriptTextRecord::dirty, uint8_t{1});
}
}
