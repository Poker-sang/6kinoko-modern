// Production ACT clone helper and writer; compilation uses the real source VM.
#include "kinoko/act_script_text.hpp"
#include "kinoko/act_host.h"
#include "kinoko/file_io_layout.h"
#include "kinoko/legacy_method_entries.h"
#include <array>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace {
using namespace kinoko::act;
int output_mode = 0, output_mode_reads = 0;
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
struct Script {
    ScriptTextRecord record{};
    Script() { record.file_name.capacity = kinoko::legacy::StringView::inline_capacity; }
    ~Script() {
        std::free(record.buffer);
        kinoko::legacy::StringView(&record.file_name).destroy();
    }
    Script(const Script&) = delete;
    Script& operator=(const Script&) = delete;
    ScriptTextView view() { return ScriptTextView(&record); }
    void bytes(const char* input, size_t allocation_size, int32_t payload_size) {
        auto* value = static_cast<char*>(std::malloc(allocation_size));
        if (!value) throw std::bad_alloc();
        std::memcpy(value, input, allocation_size);
        std::free(record.buffer);
        record.buffer = value;
        record.size = payload_size;
    }
};
void expect_text(const Script& script, const char* text) {
    const auto length = std::strlen(text);
    require(script.record.size == static_cast<int32_t>(length + 1), "copy size includes one terminator");
    require(script.record.buffer && std::memcmp(script.record.buffer, text, length + 1) == 0,
        "copied text is terminated and has the expected extent");
}
void payload_boundaries() {
    Script source, destination;
    // The visible suffix makes an overread deterministic without requiring a crash.
    source.bytes("abcNEXT", 8, 3);
    copy_script_text(destination.view(), source.view());
    expect_text(destination, "abc");
    require(source.record.size == 3 && std::memcmp(source.record.buffer, "abcNEXT", 8) == 0,
        "copy does not alter source payload or following bytes");

    source.bytes("xyz", 3, 3); // exactly allocated, no terminator
    copy_script_text(destination.view(), source.view());
    expect_text(destination, "xyz");

    const char embedded[] = {'a', '\0', 'b', 'c'};
    source.bytes(embedded, sizeof(embedded), sizeof(embedded));
    copy_script_text(destination.view(), source.view());
    expect_text(destination, "a");

    source.bytes("ignored", 8, 0);
    copy_script_text(destination.view(), source.view());
    expect_text(destination, "");
    std::free(source.record.buffer); source.record.buffer = nullptr;
    copy_script_text(destination.view(), source.view());
    expect_text(destination, "");
}
void clone_semantics() {
    Script source, destination;
    source.bytes("selfTAIL", 9, 4);
    copy_script_text(source.view(), source.view());
    expect_text(source, "self"); // read finishes before the old allocation is freed

    std::memset(&destination.record.callbacks, 0xa5, sizeof(destination.record.callbacks));
    std::array<unsigned char, sizeof(destination.record.callbacks)> callbacks;
    std::memcpy(callbacks.data(), &destination.record.callbacks, callbacks.size());
    destination.record.unknown88 = 0x12345678;
    destination.record.compiled = 1;
    kinoko::legacy::StringView(&destination.record.file_name).assign("old-name", 8);
    copy_script_text(destination.view(), source.view());
    expect_text(destination, "self");
    require(destination.record.compiled == 1 && destination.record.dirty == 1,
        "SetText retains destination compiled flag and marks it dirty");
    require(destination.record.file_name.length == 0, "SetText clears the filename");
    require(destination.record.unknown88 == 0x12345678 &&
        std::memcmp(callbacks.data(), &destination.record.callbacks, callbacks.size()) == 0,
        "callbacks and unknown fields remain constructor owned");

    source.record.compiled = 1;
    source.record.size = -1; // compiled input does not inspect its binary payload
    copy_script_text(destination.view(), source.view());
    expect_text(destination, "/* This script is compiled. Can't read this. Don't edit this.*/");
    require(source.record.compiled == 1 && destination.record.compiled == 1,
        "compiled placeholder preserves both flags");
}
void invalid_extent() {
    Script source, destination;
    destination.bytes("keep", 5, 5);
    for (const int32_t size : {-1, 1}) {
        source.record.size = size; // null storage: negative or non-empty is invalid
        bool rejected = false;
        try { copy_script_text(destination.view(), source.view()); }
        catch (const std::invalid_argument&) { rejected = true; }
        require(rejected, "invalid source extent is rejected before copying");
        expect_text(destination, "keep");
    }
}

struct Stream {
    KinokoArchiveReader reader{};
    std::vector<unsigned char> bytes;
    size_t position = 0;
    int transfers = 0, fail_at = 0;
    ScriptTextRecord& script;
    const uint8_t original_flag;
    bool saw_original_flag = true;
    bool change_mode_after_first_write = false;

    explicit Stream(Script& source, int failure = 0)
        : fail_at(failure), script(source.record), original_flag(script.compiled) {
        static const KinokoReaderMethods methods = [] {
            KinokoReaderMethods table{};
            // Rebuild's thiscall table uses the existing fastcall receiver shim;
            // modern's table directly declares that same native entry ABI.
            table.transfer = reinterpret_cast<decltype(table.transfer)>(&transfer);
            table.seek = reinterpret_cast<decltype(table.seek)>(&seek);
            return table;
        }();
        reader.methods = &methods;
        reader.handle = reinterpret_cast<decltype(reader.handle)>(this);
    }
    static int32_t __fastcall transfer(KinokoArchiveReader* reader, void*, void* data, uint32_t size) {
        auto& stream = *reinterpret_cast<Stream*>(reader->handle);
        stream.saw_original_flag &= stream.script.compiled == stream.original_flag;
        if (++stream.transfers == stream.fail_at) return 0;
        if (stream.change_mode_after_first_write && stream.transfers == 1) output_mode = !output_mode;
        if (stream.position + size > stream.bytes.size()) stream.bytes.resize(stream.position + size);
        if (size) std::memcpy(stream.bytes.data() + stream.position, data, size);
        stream.position += size;
        return 1;
    }
    static uint32_t __fastcall seek(KinokoArchiveReader* reader, void*, int32_t distance, uint32_t origin) {
        auto& stream = *reinterpret_cast<Stream*>(reader->handle);
        const auto base = origin == 0 ? 0 : origin == 1 ? stream.position : stream.bytes.size();
        stream.position = static_cast<size_t>(static_cast<int64_t>(base) + distance);
        return static_cast<uint32_t>(stream.position);
    }
    int write() {
        output_mode_reads = 0;
        const int result = kinoko_method_write_act_script(&script, nullptr, &reader);
        require(output_mode_reads == 1, "writer samples output mode once");
        require(saw_original_flag && script.compiled == original_flag,
            "writer preserves live script format during callbacks, failure and success");
        return result;
    }
};
template<class T> void append(std::vector<unsigned char>& bytes, T value) {
    const auto* first = reinterpret_cast<const unsigned char*>(&value);
    bytes.insert(bytes.end(), first, first + sizeof(value));
}
void append_text(std::vector<unsigned char>& bytes, const char* value) {
    const auto size = static_cast<uint32_t>(std::strlen(value));
    append(bytes, size);
    bytes.insert(bytes.end(), value, value + size);
}
void writer_retry() {
    Script source;
    const char text[] = "return 42;";
    source.bytes(text, sizeof(text), sizeof(text));
    kinoko::legacy::StringView(&source.record.file_name).assign("a.nut", 5);
    output_mode = 0;
    Stream plain(source);
    require(plain.write() == 1, "write ordinary source payload");
    std::vector<unsigned char> expected;
    append(expected, uint8_t{1}); append(expected, uint32_t{2});
    append_text(expected, "compiled"); append(expected, uint32_t{2});
    append_text(expected, "filePath"); append(expected, uint32_t{3});
    append(expected, uint8_t{0}); append_text(expected, "a.nut");
    const auto prefix = expected;
    append(expected, static_cast<uint32_t>(sizeof(text)));
    expected.insert(expected.end(), text, text + sizeof(text));
    require(plain.bytes == expected, "source wire retains schema, property order and size prefix");

    // Compact header, properties, length placeholder and the first bytecode write.
    // Every failure is retried on the same live source through the real compiler.
    for (int failure = 1; failure <= 6; ++failure) {
        output_mode = 1;
        Stream rejected(source, failure);
        require(rejected.write() == 0, "injected compact write failure is reported");
        Stream retry(source);
        retry.change_mode_after_first_write = true;
        require(retry.write() == 1, "failed compact write can be retried without relabeling source bytes");
        const size_t bytecode_prefix = 1 + 1 + 4 + 5;
        uint32_t bytecode_size = 0; uint16_t magic = 0;
        require(retry.bytes.size() >= bytecode_prefix + 6, "retry emitted bytecode");
        std::memcpy(&bytecode_size, retry.bytes.data() + bytecode_prefix, sizeof(bytecode_size));
        std::memcpy(&magic, retry.bytes.data() + bytecode_prefix + 4, sizeof(magic));
        require(retry.bytes[0] == 0 && retry.bytes[1] == 1 && magic == 0xfafa &&
            bytecode_size == retry.bytes.size() - bytecode_prefix,
            "sampled compact mode retains inclusive bytecode length and original magic");
    }
    const char invalid[] = "local = ;";
    source.bytes(invalid, sizeof(invalid), sizeof(invalid));
    output_mode = 1;
    Stream compile_error(source);
    require(compile_error.write() == 0, "compiler rejection preserves the source format");

    // Already compiled buffers pass through directly, with no extra size field.
    source.bytes(text, sizeof(text), sizeof(text)); source.record.compiled = 1;
    output_mode = 0;
    Stream rejected(source, 1);
    require(rejected.write() == 0, "failed expanded write keeps already compiled state");
    Stream passthrough(source);
    require(passthrough.write() == 1, "retry already compiled payload");
    expected = prefix;
    expected.insert(expected.end(), text, text + sizeof(text));
    require(passthrough.bytes == expected, "compiled passthrough preserves original wire without size prefix");
}
}
extern "C" int32_t kinoko_act_script_output_compiled() { ++output_mode_reads; return output_mode; }
extern "C" void kinoko_trace(const char*) {}
extern "C" void kinoko_trace_i32(const char*, int32_t) {}
int main() {
    try {
        payload_boundaries(); clone_semantics(); invalid_extent(); writer_retry();
        std::puts("ACT script text contract passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "ACT script text contract: %s\n", error.what());
        return 1;
    }
}
