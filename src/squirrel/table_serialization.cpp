#include "kinoko/squirrel_host_object.hpp"
#include "kinoko/savedata.h"
#include "kinoko/runtime_options.hpp"
#include "kinoko/base_utilities.h"
#include "kinoko/squirrel_game_objects.h"
#include "kinoko/squirrel_host_compat.h"
#include <squirrel.h>
#include "kinoko/file_service.hpp"
#include "kinoko/atomic_file.hpp"
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>

extern "C" struct SQVM *kinoko_primary_vm;
// Savedata's SqPlus references require the live primary VM at each recursive
// container boundary, distinct from the compiled LocalScript VM.
namespace { HSQUIRRELVM serialization_vm() { return kinoko_primary_vm; } }

extern "C" void kinoko_trace(const char *);
extern "C" void kinoko_trace_i32(const char *, int32_t);

namespace kinoko::savedata {
namespace {
constexpr uint32_t kMaximumString = 0x1000000u;
constexpr uint32_t kMaximumArrayLength = 0x100000u;
constexpr uint32_t kFileBufferSize = 0x20000u;
// The wire format is a tree. Bound native recursion independently of its byte
// budget; compact containers can otherwise exhaust the C++ and VM stacks.
constexpr unsigned kMaximumNesting = 256;

// Recovered stream prefix: borrowed buffer followed by cursor and limit.
// memcpy permits the original unaligned callers without integer pointers.
struct StreamPrefix { unsigned char* buffer; int32_t position; int32_t limit; };
static_assert(sizeof(StreamPrefix) == sizeof(void*) + 8);
struct TableStream {
    unsigned char *buffer;
    int32_t position;
    int32_t limit;

    explicit TableStream(int32_t *legacy) noexcept {
        StreamPrefix prefix{};
        if (legacy) std::memcpy(&prefix, legacy, sizeof prefix);
        buffer = prefix.buffer; position = prefix.position; limit = prefix.limit;
    }
    TableStream(unsigned char *data, int32_t size) noexcept
        : buffer(data), position(0), limit(size) {}
    void publish(int32_t *legacy) const noexcept {
        if (legacy) std::memcpy(reinterpret_cast<unsigned char*>(legacy) + offsetof(StreamPrefix, position), &position, sizeof(position));
    }
    unsigned char* take(uint32_t size) noexcept {
        if (!buffer || position < 0 || limit < position ||
            size > static_cast<uint32_t>(limit - position)) return nullptr;
        auto* start = buffer + position;
        position += static_cast<int32_t>(size);
        return start;
    }
    template<class T> bool read(T &value) noexcept {
        const auto* data = take(sizeof(value));
        if (!data) return false;
        std::memcpy(&value, data, sizeof(value));
        return true;
    }
    template<class T> bool write(const T &value) noexcept {
        return write_bytes(&value, sizeof(value));
    }
    bool write_bytes(const void *bytes, uint32_t size) noexcept {
        if (!bytes && size) return false;
        auto* destination = take(size);
        if (!destination) return false;
        if (size) std::memcpy(destination, bytes, size);
        return true;
    }
};

// The path entries transfer one external reference. All recursive calls
// borrow their wrapper and release their own temporary values on return.
struct Object {
    kinoko::script::ObjectStorage storage{};
    Object() { kinoko_sqplus_object_initialize(raw()); }
    Object(const void* vtable, int32_t type, intptr_t data) : storage{vtable, kinoko::script::borrowed_value(type, data)} {}
    Object(const Object&) = delete;
    Object& operator=(const Object&) = delete;
    ~Object() { kinoko_sqplus_object_destroy(raw()); }
    int32_t *raw() noexcept { return reinterpret_cast<int32_t*>(&storage); }
    int32_t type() const noexcept { return static_cast<int32_t>(storage.value._type); }
    intptr_t data() const noexcept { return kinoko::script::data_bits(storage.value); }
    bool assign(int32_t type_tag, intptr_t bits) noexcept {
        return kinoko_squirrel_object_from_pair(raw(), type_tag, bits) != 0;
    }
};
static_assert(sizeof(Object) == sizeof(kinoko::script::ObjectStorage));

bool read_string(TableStream &stream, Object &object) {
    uint32_t length = 0;
    if (!stream.read(length) || length > kMaximumString) return false;
    // The VM bridge copies the bounded span and handles embedded NULs itself.
    const auto* text = reinterpret_cast<const char*>(stream.take(length));
    return text && kinoko_squirrel_object_from_string(object.raw(), text, length) != 0;
}

bool write_string(TableStream &stream, Object &object) {
    const char *text = nullptr;
    if (!kinoko_squirrel_object_string(object.raw(), &text)) return false;
    const uint32_t length = static_cast<uint32_t>(std::strlen(text));
    return stream.write(length) && stream.write_bytes(text, length);
}

bool read_table(TableStream& stream, Object& parent, unsigned nesting = 1) {
    auto* vm = serialization_vm();
    if (!stream.buffer || !vm || nesting > kMaximumNesting) return false;
    if (nesting == 1) sq_reservestack(vm, 8);
    for (;;) {
        uint32_t type = 0, key_type = 0;
        if (!stream.read(type)) return false;
        if ((type & 0x7eu) == 0) return true; // OT_NULL terminates each container.
        if (!stream.read(key_type)) return false;
        Object key, value;
        if (key_type == OT_INTEGER) {
            int32_t number = 0;
            if (!stream.read(number) || !key.assign(key_type, number)) return false;
        } else if (key_type == OT_STRING) {
            if (!read_string(stream, key)) return false;
        } else {
            return false;
        }

        switch (type) {
        case OT_INTEGER: {
            // Sign-extend the 32-bit wire integer on wider VMs.
            int32_t number = 0;
            if (!stream.read(number) || !value.assign(type, number)) return false;
            break;
        }
        case OT_FLOAT: {
            uint32_t bits = 0;
            if (!stream.read(bits) || !value.assign(type, bits)) return false;
            break;
        }
        case OT_BOOL: {
            uint8_t boolean = 0;
            if (!stream.read(boolean) || !value.assign(type, boolean)) return false;
            break;
        }
        case OT_STRING:
            if (!read_string(stream, value)) return false;
            break;
        case OT_ARRAY: {
            uint32_t count = 0;
            if (!stream.read(count) || count > kMaximumArrayLength ||
                !kinoko_sqplus_object_new_array(value.raw(), static_cast<int32_t>(count))) return false;
            break;
        }
        case OT_TABLE:
            if (!kinoko_sqplus_object_new_table(value.raw())) return false;
            break;
        default:
            return false;
        }
        // Publish the child before decoding its entries, preserving partial reads.
        if (!kinoko_sqplus_object_raw_set_object(parent.raw(), key.raw(), value.raw())) return false;
        if ((type == OT_ARRAY || type == OT_TABLE) && !read_table(stream, value, nesting + 1)) return false;
    }
}

struct ContainerPath {
    const ContainerPath* parent;
    int32_t type;
    intptr_t data;
    unsigned nesting;
};

bool write_table(TableStream& stream, Object& input, const ContainerPath* ancestors = nullptr) {
    auto* vm = serialization_vm();
    const ContainerPath path{ancestors, input.type(), input.data(),
        ancestors ? ancestors->nesting + 1 : 1};
    if (!stream.buffer || !vm || path.nesting > kMaximumNesting) return false;
    // A shared child in separate branches is still serialized twice.
    for (auto* ancestor = ancestors; ancestor; ancestor = ancestor->parent)
        if (ancestor->type == path.type && ancestor->data == path.data) return false;

    // BeginIteration leaves a container and an iterator on the VM stack for
    // each active ancestor. Reserve once and pop on every exit path.
    if (!ancestors) sq_reservestack(vm, 2 * kMaximumNesting + 8);
    if (!kinoko_sqplus_object_begin_iteration(input.raw())) return false;
    struct EndIteration {
        ~EndIteration() { kinoko_sqplus_object_end_iteration(); }
    } iteration;

    for (;;) {
        Object key, value;
        if (!kinoko_sqplus_object_next(key.raw(), value.raw()))
            return stream.write(static_cast<uint32_t>(OT_NULL));
        const auto type = static_cast<uint32_t>(value.type());
        if ((type & 0x7eu) == 0) continue; // Omit unsupported values before the tag.
        if (!stream.write(type)) return false;
        const auto key_type = static_cast<uint32_t>(key.type());
        if (key_type == OT_INTEGER) {
            if (!stream.write(key_type) || !stream.write(static_cast<int32_t>(key.data()))) return false;
        } else if (key_type == OT_STRING) {
            if (!stream.write(key_type) || !write_string(stream, key)) return false;
        } else {
            return false;
        }

        switch (type) {
        case OT_INTEGER:
        case OT_FLOAT:
            if (!stream.write(static_cast<int32_t>(value.data()))) return false;
            break;
        case OT_BOOL:
            if (!stream.write(static_cast<uint8_t>(value.data()))) return false;
            break;
        case OT_STRING:
            if (!write_string(stream, value)) return false;
            break;
        case OT_ARRAY: {
            const auto count = kinoko_sqplus_object_size(value.raw());
            // Null elements are omitted. A sparse array can fit in the byte
            // budget even when the reader would reject its declared length.
            if (count < 0 || static_cast<uint32_t>(count) > kMaximumArrayLength ||
                !stream.write(count)) return false;
            [[fallthrough]];
        }
        case OT_TABLE:
            if (!write_table(stream, value, &path)) return false;
            break;
        default:
            return false;
        }
    }
}

using kinoko::io::File;
using Bytes = std::unique_ptr<unsigned char, decltype(&std::free)>;
Bytes allocate_buffer() {
    return Bytes(static_cast<unsigned char *>(std::malloc(kFileBufferSize)), &std::free);
}

int32_t load_file(const char *path, Object input) {
    kinoko_trace("savedata:load-begin");
    kinoko_trace(path);
    int32_t result = 0;
    {
        const auto selected=kinoko::runtime::save_path(path);
        File file(selected.c_str(), KINOKO_FILE_READ_SHARED,!kinoko::runtime::options().save_dir.empty());
        if (file) {
            auto encoded = allocate_buffer();
            auto decoded = allocate_buffer();
            uint32_t encoded_size = 0;
            if (encoded && decoded &&
                file.read(&encoded_size, sizeof(encoded_size)) && encoded_size <= kFileBufferSize &&
                file.read(encoded.get(), encoded_size)) {
                const int32_t decoded_size = kinoko_decompress_buffer(
                    encoded.get(), static_cast<int32_t>(encoded_size),
                    decoded.get(), kFileBufferSize);
                kinoko_trace_i32("savedata:decoded-size", decoded_size);
                if (decoded_size > 0) {
                    TableStream stream(decoded.get(), decoded_size);
                    result = read_table(stream, input);
                    kinoko_trace_i32("savedata:decoded-consumed", stream.position);
                }
            }
        }
    }
    kinoko_trace_i32("savedata:load-result", result);
    return result;
}

int32_t save_file(const char *path, Object input) {
    kinoko_trace("savedata:save-begin");
    kinoko_trace(path);
    int32_t result = 0;
    // Finish serialization, then replace the save only after every file write
    // succeeds. Conversion, compression and I/O failures preserve the old save.
    auto raw = allocate_buffer();
    auto encoded = allocate_buffer();
    if (raw && encoded) {
        TableStream stream(raw.get(), kFileBufferSize);
        if (write_table(stream, input)) {
            kinoko_trace_i32("savedata:raw-size", stream.position);
            const uint32_t encoded_size = static_cast<uint32_t>(kinoko_compress_buffer(
                raw.get(), stream.position, encoded.get(), kFileBufferSize));
            kinoko_trace_i32("savedata:encoded-size", static_cast<int32_t>(encoded_size));
            if (encoded_size && encoded_size <= kFileBufferSize) {
                const auto selected=kinoko::runtime::save_path(path);
                kinoko::io::AtomicFile file(selected.c_str(), !kinoko::runtime::options().save_dir.empty());
                if (file &&
                    file.write(&encoded_size, sizeof(encoded_size)) &&
                    file.write(encoded.get(), encoded_size) && file.commit()) result = 1;
            }
        }
    }
    kinoko_trace_i32("savedata:save-result", result);
    return result;
}
} // namespace
} // namespace kinoko::savedata

// Registration uses the named path entry; by-value object ownership is preserved.
// All recursion, byte transfer and ownership live in named C++ routines above.
int32_t kinoko_savedata_read_table_entry(int32_t *stream, const void* vtable,
                                      int32_t type, intptr_t data) {
    kinoko::savedata::TableStream view(stream);
    kinoko::savedata::Object input(vtable, type, data);
    const auto result = kinoko::savedata::read_table(view, input);
    view.publish(stream);
    return result;
}
int32_t kinoko_savedata_write_table_entry(int32_t *stream, const void* vtable,
                                      int32_t type, intptr_t data) {
    kinoko::savedata::TableStream view(stream);
    kinoko::savedata::Object input(vtable, type, data);
    const auto result = kinoko::savedata::write_table(view, input);
    view.publish(stream);
    return result;
}
int32_t kinoko_savedata_load_file_entry(const char* path, const void* vtable, int32_t type, intptr_t data) {
    return kinoko::savedata::load_file(path, {vtable, type, data});
}
int32_t kinoko_savedata_save_file_entry(const char* path, const void* vtable, int32_t type, intptr_t data) {
    return kinoko::savedata::save_file(path, {vtable, type, data});
}
