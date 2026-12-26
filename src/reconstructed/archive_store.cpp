#include "kinoko/runtime_util.hpp"
#include "kinoko/file_io.h"
#include "kinoko/file_service.hpp"
#include "kinoko/compat/resource_rules.hpp"
#include "kinoko/compat/archive_index.hpp"
#include "kinoko/archive_random.h"

#include <zlib.h>
#include <cstdint>
#include <cstring>
#include <exception>
#include <list>
#include <map>
#include <string>
#include <vector>
#include <utility>
extern "C" { int32_t kinoko_archive_count = 0; }
namespace {
struct Entry {
    std::string path;
    uint32_t archive,offset,size;
};
// Original 410750 stores unsigned CRC keys and an insertion-ordered collision
// chain. Path spelling stays unchanged; only the hash copy is lowercased.
std::map<uint32_t,std::list<Entry>> entries;
std::vector<std::string> archives;
using kinoko::io::File;
uint32_t path_hash(const std::string &path) {
    std::vector<char> lowered(path.begin(),path.end());lowered.push_back('\0');
    kinoko::lower_asset_name(lowered.data(),static_cast<uint32_t>(lowered.size()));
    // 4107B0 passes strlen+1 in EAX; the terminating NUL is part of CRC32.
    return static_cast<uint32_t>(crc32(0,reinterpret_cast<const Bytef*>(lowered.data()),
                                     static_cast<uInt>(lowered.size())));
}
void insert(const char *path,uint32_t archive,uint32_t offset,uint32_t size) {
    auto &chain=entries[path_hash(path)];
    for(auto &entry:chain) {
        if(kinoko::compare_asset_names(entry.path.c_str(),path)==0) {
            entry.archive=archive;entry.offset=offset;entry.size=size;return;
        }
    }
    chain.push_back(Entry{path,archive,offset,size});
}
}
extern "C" int32_t kinoko_archive_insert(const char *path,uint32_t archive,uint32_t offset,uint32_t size) try {
    if(!path) return 0;
    insert(path, archive, offset, size);
    return 1;
} catch (const std::exception&) {
    return 0;
}
extern "C" int32_t kinoko_archive_mount(const char *path) try {
    if(!path) return 0;
    File file(path,KINOKO_FILE_READ);if(!file) return 0;
    // 410500 publishes the archive path before reading its header or index.
    const auto archive=static_cast<uint32_t>(archives.size());
    archives.emplace_back(path);kinoko_archive_count=static_cast<int32_t>(archives.size());
    uint8_t count_bytes[2]{}, size_bytes[4]{};
    // Keep disk field width/endianness independent of the host layout.
    if (!file.read(count_bytes,sizeof(count_bytes)) || !file.read(size_bytes,sizeof(size_bytes))) return 0;
    const auto count=kinoko::compat::read_le16(count_bytes);
    const auto size=kinoko::compat::read_le32(size_bytes);
    // Reject a truncated index before allocating its untrusted declared size.
    // Keep the early archive registration above and allow index padding.
    const auto file_size=kinoko_file_size(file.get());
    if (file_size<kinoko::compat::dat_header_bytes ||
        uint64_t{size}>static_cast<uint64_t>(file_size)-kinoko::compat::dat_header_bytes) return 0;
    std::vector<uint8_t> bytes(size);
    if(size && !file.read(bytes.data(),size)) return 0;
    file.close();
    kinoko_decode_archive_index(bytes.data(),size);
    kinoko::compat::DatIndexCursor cursor(bytes.data(),size);
    for(uint32_t i=0;i<count;++i) {
        kinoko::compat::DatIndexEntry entry{};
        if (!cursor.next(entry)) return 0;
        // Match the former string+c_str boundary, including embedded NUL.
        const std::string name(entry.path);
        insert(name.c_str(),archive,entry.offset,entry.size);
    }
    return 1;
} catch (const std::exception&) {
    // Preserve any path and entries already published, as on a short read.
    return 0;
}
extern "C" KinokoFile* kinoko_archive_open_entry(const char *path,uint32_t *offset,uint32_t *size) try {
    if(!path || !offset || !size) return 0;
    *offset=*size=0;
    const auto normalized=kinoko::compat::runtime_archive_lookup_path(path);
    const auto found=entries.find(path_hash(normalized));
    if(found==entries.end()) return 0;
    const auto &chain=found->second;
    for(const auto &entry:chain) {
        // Original bypasses the name comparison if there is no collision
        // successor. Keep that subtle single-entry CRC behavior.
        if(chain.size()!=1 && kinoko::compare_asset_names(entry.path.c_str(),normalized.c_str())!=0) continue;
        if(entry.archive>=archives.size()) return 0;
        *offset=entry.offset;*size=entry.size;
        File file(archives[entry.archive].c_str(),KINOKO_FILE_READ);if(!file) return 0;
        // DAT offsets are unsigned 32-bit positions, not signed seek deltas.
        // A failed seek must not hand a caller the archive header as its entry.
        if (kinoko_file_seek(file.get(),entry.offset,KINOKO_FILE_BEGIN)!=entry.offset) return 0;
        return file.detach();
    }
    return 0;
} catch (const std::exception&) {
    // Let the reader dispose its pending allocation if path lookup fails.
    return nullptr;
}

extern "C" void kinoko_archive_initialize(void) {
    entries.clear(); archives.clear(); kinoko_archive_count = 0;
}
