// Production ACT clone helper and writer; compilation uses the real source VM.
#include "kinoko/act_script_text.hpp"
#include "kinoko/act_host.h"
#include "kinoko/act_runtime.h"
#include "kinoko/file_io_layout.h"
#include "kinoko/legacy_method_entries.h"
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <new>
#include <stdexcept>
#include <vector>

namespace { bool fail_next_cpp_allocation = false; }
void* operator new(std::size_t size) {
    if (fail_next_cpp_allocation) {
        fail_next_cpp_allocation = false;
        throw std::bad_alloc();
    }
    if (void* value = std::malloc(size ? size : 1)) return value;
    throw std::bad_alloc();
}
void operator delete(void* value) noexcept { std::free(value); }
void operator delete(void* value, std::size_t) noexcept { std::free(value); }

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

void payload_assignment() {
    Script source, destination;
    const char payload[] = {'a', '\0', 'b', 'c'};
    source.bytes(payload, sizeof(payload), sizeof(payload));
    source.record.compiled = 1;
    const char path[] = "an independently owned ACT script filename.nut";
    kinoko::legacy::StringView(&source.record.file_name).assign(path, sizeof(path) - 1);
    destination.bytes("keep", 5, 5);
    kinoko::legacy::StringView(&destination.record.file_name).assign("old-name.nut", 12);
    std::memset(&destination.record.callbacks, 0xa5, sizeof(destination.record.callbacks));
    destination.record.unknown88 = 0x12345678;
    const auto before = destination.record;
    std::array<unsigned char, sizeof(ScriptTextRecord)> before_bytes;
    std::memcpy(before_bytes.data(), &destination.record, before_bytes.size());

    // Filename allocation failure follows successful payload allocation. The
    // live record must retain both its old extent and its old owned storage.
    fail_next_cpp_allocation = true;
    bool rejected = false;
    try { assign_script_payload(destination.view(), source.view()); }
    catch (const std::bad_alloc&) { rejected = true; }
    fail_next_cpp_allocation = false;
    require(rejected && std::memcmp(&destination.record, before_bytes.data(), before_bytes.size()) == 0,
        "failed assignment preserves the entire destination record");
    expect_text(destination, "keep");
    require(std::strcmp(kinoko::legacy::StringView(&destination.record.file_name).data(), "old-name.nut") == 0,
        "failed assignment keeps the original filename");

    assign_script_payload(destination.view(), source.view());
    require(destination.record.size == sizeof(payload) && destination.record.compiled == 1 && destination.record.dirty == 1,
        "retry copies binary extent and flag without text conversion");
    require(destination.record.buffer != source.record.buffer &&
        std::memcmp(destination.record.buffer, payload, sizeof(payload)) == 0,
        "assignment owns an exact binary payload copy");
    require(std::strcmp(kinoko::legacy::StringView(&destination.record.file_name).data(), path) == 0 &&
        kinoko::legacy::StringView(&destination.record.file_name).data() != kinoko::legacy::StringView(&source.record.file_name).data(),
        "assignment independently owns the copied filename");
    require(destination.record.unknown88 == before.unknown88 &&
        std::memcmp(&destination.record.callbacks, &before.callbacks, sizeof(before.callbacks)) == 0,
        "assignment preserves callback ownership and unknown fields");
    assign_script_payload(destination.view(), destination.view());
    require(destination.record.size == sizeof(payload) &&
        std::memcmp(destination.record.buffer, payload, sizeof(payload)) == 0 &&
        std::strcmp(kinoko::legacy::StringView(&destination.record.file_name).data(), path) == 0,
        "self assignment finishes both copies before releasing either source");

    std::free(source.record.buffer); source.record.buffer = nullptr;
    std::array<unsigned char, sizeof(ScriptTextRecord)> valid;
    std::memcpy(valid.data(), &destination.record, valid.size());
    for (const int32_t size : {-1, 1}) {
        source.record.size = size;
        rejected = false;
        try { assign_script_payload(destination.view(), source.view()); }
        catch (const std::invalid_argument&) { rejected = true; }
        require(rejected && std::memcmp(&destination.record, valid.data(), valid.size()) == 0,
            "invalid assignment extent leaves all destination state unchanged");
    }
    source.record.size = 0;
    assign_script_payload(destination.view(), source.view());
    require(destination.record.size == 0 && destination.record.buffer && *destination.record.buffer == '\0',
        "zero-length assignment owns initialized empty storage");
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

struct Files {
    std::filesystem::path directory;
    int sequence = 0;
    Files() {
        const auto stamp = std::chrono::high_resolution_clock::now().time_since_epoch().count();
        const auto base = std::filesystem::current_path() / ("act-script-read-" + std::to_string(stamp));
        directory = base;
        while (!std::filesystem::create_directory(directory)) directory = base.string() + "-" + std::to_string(++sequence);
        std::printf("Retained ACT script fixtures: %s\n", directory.string().c_str());
    }
    std::filesystem::path save(const std::vector<unsigned char>& bytes, size_t length) {
        const auto path = directory / (std::to_string(++sequence) + ".bin");
        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(length));
        require(file.good(), "write retained ACT input fixture");
        return path;
    }
};
int read_file(Script& script, const std::filesystem::path& path, bool guarded, bool properties_only = false) {
    KinokoArchiveReader* reader = nullptr;
    require(kinoko_reader_open(&reader, path.string().c_str()) != 0, "open actual ACT file reader");
    const std::unique_ptr<KinokoArchiveReader, decltype(&kinoko_reader_close)> owner(reader, &kinoko_reader_close);
    if (properties_only) return kinoko_act_read_script_properties(&script.record, reader);
    return guarded ? kinoko_act_load_script(&script.record, reader)
        : kinoko_method_read_act_script(&script.record, nullptr, &reader, 1);
}
std::vector<unsigned char> encoded_script(bool schema, bool with_path, const char* path) {
    std::vector<unsigned char> bytes;
    append(bytes, static_cast<uint8_t>(schema));
    if (schema) {
        append(bytes, uint32_t{with_path ? 2u : 1u});
        // Values are read in map order even when descriptors are reversed.
        if (with_path) { append_text(bytes, "filePath"); append(bytes, uint32_t{3}); }
        append_text(bytes, "compiled"); append(bytes, uint32_t{2});
    }
    append(bytes, uint8_t{0});
    if (with_path) append_text(bytes, path);
    append(bytes, uint32_t{4});
    const char body[] = "new";
    bytes.insert(bytes.end(), body, body + sizeof(body));
    return bytes;
}
void reader_retry() {
    Files files;
    const auto complete = encoded_script(true, true, "new-path.nut");
    const auto complete_file = files.save(complete, complete.size());
    for (bool guarded : {false, true}) {
        for (size_t length = 0; length < complete.size(); ++length) {
            Script target;
            target.bytes("keep", 5, 5);
            target.record.compiled = 1; target.record.dirty = 1;
            kinoko::legacy::StringView(&target.record.file_name).assign("previous-owned-path.nut", 23);
            std::array<unsigned char, sizeof(ScriptTextRecord)> before;
            std::memcpy(before.data(), &target.record, before.size());
            const auto truncated = files.save(complete, length);
            require(read_file(target, truncated, guarded) == 0, "reject every truncated record, including successful short virtual reads");
            require(std::memcmp(before.data(), &target.record, before.size()) == 0,
                "failed read preserves original payload pointer, size, flags, path owner and callback storage");
            expect_text(target, "keep");
            require(read_file(target, complete_file, guarded) == 1, "same object accepts a complete retry");
            expect_text(target, "new");
            require(target.record.compiled == 0 && target.record.dirty == 1 &&
                std::strcmp(kinoko::legacy::StringView(&target.record.file_name).data(), "new-path.nut") == 0,
                "successful retry publishes metadata and payload together");
        }
    }
    // A rejected replacement schema must not poison the next compact record.
    const auto replacement = encoded_script(true, false, "");
    const auto replacement_file = files.save(replacement, replacement.size());
    const auto compact = encoded_script(false, true, "compact-path.nut");
    const auto compact_file = files.save(compact, compact.size());
    const auto compact_replacement = encoded_script(false, false, "");
    const auto compact_replacement_file = files.save(compact_replacement, compact_replacement.size());
    for (bool guarded : {false, true}) {
        Script target;
        require(read_file(target, complete_file, guarded) == 1, "seed shared two-property schema");
        const auto short_payload = files.save(replacement, replacement.size() - 1);
        require(read_file(target, short_payload, guarded) == 0, "reject replacement schema with truncated payload");
        require(read_file(target, compact_file, guarded) == 1, "compact retry reuses last successful schema");
        require(std::strcmp(kinoko::legacy::StringView(&target.record.file_name).data(), "compact-path.nut") == 0,
            "failed replacement did not remove the filePath descriptor");
        require(read_file(target, replacement_file, guarded) == 1 &&
            read_file(target, compact_replacement_file, guarded) == 1,
            "successful schema replacement remains reusable for compact records");
        require(std::strcmp(kinoko::legacy::StringView(&target.record.file_name).data(), "compact-path.nut") == 0,
            "omitted properties retain their previous native values");
    }
    Script target;
    require(read_file(target, complete_file, false) == 1, "restore schema before properties-only failure");
    const size_t replacement_header = replacement.size() - 1 - 4 - 4;
    const auto short_properties = files.save(replacement, replacement_header);
    require(read_file(target, short_properties, false, true) == 0 && read_file(target, compact_file, false) == 1,
        "properties-only entry also keeps the previous schema after a short value read");
}
}
extern "C" int32_t kinoko_act_script_output_compiled() { ++output_mode_reads; return output_mode; }
extern "C" void kinoko_trace(const char*) {}
extern "C" void kinoko_trace_i32(const char*, int32_t) {}
int main() {
    try {
        payload_boundaries(); clone_semantics(); invalid_extent(); payload_assignment(); writer_retry(); reader_retry();
        std::puts("ACT script text contract passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "ACT script text contract: %s\n", error.what());
        return 1;
    }
}
