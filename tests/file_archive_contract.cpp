#include "kinoko/mod_resources.hpp"
#include "kinoko/archive.hpp"
#include "allocation_failure.hpp"
#include "retained_fixture.hpp"
#include <fstream>
#include "kinoko/file_io_layout.h"
#include "kinoko/archive_random.h"
#include "kinoko/legacy_string.hpp"
#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"file/archive line %d: %s\n",__LINE__,#x); return 1; } } while(0)
namespace {
struct TempFile {
    std::string storage=(retained_fixture("kinoko-archive")/"fixture.dat").string();
    const char* path=storage.c_str();
    ~TempFile() { std::printf("Retained archive fixture: %s\n",path); }
};
void word(std::vector<uint8_t>& bytes,uint32_t value) {
    for (int i=0;i<4;++i) bytes.push_back(static_cast<uint8_t>(value>>(8*i)));
}
}
int main() {
    using kinoko::test::allocations_before_failure;
    kinoko_archive_initialize();
    TempFile ordinary, dat, truncated;
    KinokoArchiveReader *writer=nullptr, *plain=nullptr, *reader=nullptr;
    const uint16_t truncated_count=1;
    const uint32_t empty_index=0;
    CHECK(kinoko_writer_open(&writer,truncated.path));
    CHECK(kinoko_writer_write(writer,&truncated_count,sizeof(truncated_count)));
    CHECK(kinoko_writer_write(writer,&empty_index,sizeof(empty_index)));
    kinoko_reader_close(writer); writer=nullptr;
    // 410500 registers an opened DAT before its index is parsed.
    CHECK(!kinoko_archive_mount(truncated.path) && kinoko_archive_count==1);
    kinoko_archive_initialize();
    // A six-byte header must not allocate up to 4 GiB merely to discover that
    // its declared index is absent. Failed mounts still publish their path.
    const uint16_t no_entries=0;
    for (const uint32_t declared_size : std::array<uint32_t,2>{1,UINT32_MAX}) {
        TempFile missing_index;
        CHECK(kinoko_writer_open(&writer,missing_index.path));
        CHECK(kinoko_writer_write(writer,&no_entries,sizeof(no_entries)));
        CHECK(kinoko_writer_write(writer,&declared_size,sizeof(declared_size)));
        kinoko_reader_close(writer); writer=nullptr;
        CHECK(!kinoko_archive_mount(missing_index.path) && kinoko_archive_count==1);
        kinoko_archive_initialize();
    }
    // Count zero and unused trailing index bytes remain valid. The size guard
    // accepts an index ending exactly at EOF, without inventing a count cap.
    TempFile padded_index;
    const uint32_t padding_size=1;
    CHECK(kinoko_writer_open(&writer,padded_index.path));
    CHECK(kinoko_writer_write(writer,&no_entries,sizeof(no_entries)));
    CHECK(kinoko_writer_write(writer,&padding_size,sizeof(padding_size)));
    CHECK(kinoko_writer_write(writer,"x",padding_size));
    kinoko_reader_close(writer); writer=nullptr;
    CHECK(kinoko_archive_mount(padded_index.path) && kinoko_archive_count==1);
    kinoko_archive_initialize();
    CHECK(kinoko_writer_open(&writer,ordinary.path));
    // Reopening the same exclusive writer must close its previous handle.
    CHECK(writer->methods->open_path(writer, nullptr, ordinary.path));
    CHECK(kinoko_writer_write(writer,"ABCDE",5));
    CHECK(writer->methods->transferred(writer, nullptr)==5);
    CHECK(kinoko_reader_seek(writer,2,KINOKO_FILE_BEGIN)==2);
    CHECK(kinoko_writer_write(writer,"x",1));
    CHECK(!writer->methods->open_path(writer, nullptr, "") && !writer->handle);
    kinoko_reader_close(writer); writer=nullptr;
    CHECK(kinoko_reader_open(&plain,ordinary.path));
    CHECK(kinoko_reader_size(plain)==5);
    char bytes[8]{};
    CHECK(kinoko_reader_read(plain,bytes,8) && plain->transferred==5);
    CHECK(std::memcmp(bytes,"ABxDE",5)==0);
    // File ReadFile returns success with zero bytes at EOF; package Read does not.
    CHECK(kinoko_reader_read(plain,bytes,1) && plain->transferred==0);
    CHECK(kinoko_reader_seek(plain,0,KINOKO_FILE_BEGIN)==0);
    // Exercise the recovered string overload via the actual thiscall table.
    KinokoArchiveReader string_reader{&kinoko_file_reader_methods,nullptr,0};
    kinoko::legacy::StringRecord path_record{};
    const char *name=ordinary.path; std::memcpy(path_record.characters,&name,sizeof(name));
    path_record.capacity=static_cast<uint32_t>(ordinary.storage.size()+1); path_record.length=static_cast<uint32_t>(std::strlen(name));
    CHECK(string_reader.methods->open_string(&string_reader, nullptr,&path_record));
    CHECK(string_reader.methods->size(&string_reader, nullptr)==5);
    string_reader.methods->destroy(&string_reader, nullptr,0);
    CHECK(string_reader.handle==nullptr);

    // Guarded forward skips use uint32_t distances. Seeking past EOF does not
    // extend this small fixture, and must not turn a high bit into a rewind.
    for (const uint32_t distance : std::array<uint32_t,3>{0x7fffffffu,0x80000000u,UINT32_MAX}) {
        CHECK(kinoko_reader_seek(plain,0,KINOKO_FILE_BEGIN)==0);
        CHECK(kinoko_reader_seek_relative(plain,distance));
        CHECK(kinoko_file_seek(plain->handle,0,KINOKO_FILE_CURRENT)==distance);
    }
    CHECK(kinoko_reader_seek(plain,0,KINOKO_FILE_BEGIN)==0);

    const std::string entry="data/fixture.bin";
    constexpr uint32_t offset=96, length=5;
    std::vector<uint8_t> index; word(index,offset); word(index,length);
    index.push_back(static_cast<uint8_t>(entry.size()));
    index.insert(index.end(),entry.begin(),entry.end());
    kinoko_decode_archive_index(index.data(),static_cast<uint32_t>(index.size()));
    CHECK(kinoko_writer_open(&writer,dat.path));
    uint16_t count=1; uint32_t index_size=static_cast<uint32_t>(index.size());
    CHECK(kinoko_writer_write(writer,&count,2));
    CHECK(kinoko_writer_write(writer,&index_size,4));
    CHECK(kinoko_writer_write(writer,index.data(),index_size));
    CHECK(kinoko_reader_seek(writer,offset,KINOKO_FILE_BEGIN)==offset);
    std::array<uint8_t,length> payload{'H','E','L','L','O'};
    const auto key=static_cast<uint8_t>((offset>>1)|0x23);
    for(auto& c:payload) c^=key;
    CHECK(kinoko_writer_write(writer,payload.data(),length));
    kinoko_reader_close(writer); writer=nullptr;
    // Exercise the tools with the same synthetic fixture as the native reader.
    std::string archive_error;
    kinoko::DatArchive archive;
    CHECK(archive.open(dat.path, 0, archive_error));
    CHECK(archive.open(archive.summary().path, 1, archive_error));
    CHECK(archive.entries().size() == 1 && archive.entries().front().archive_index == 1 &&
          archive.entries().front().path == entry);
    kinoko::AssetStore store;
    CHECK(store.mount(dat.path, archive_error));
    CHECK(store.mount(store.archives().front().summary().path, archive_error));
    const auto latest = store.find(entry);
    CHECK(store.archive_count() == 2 && store.entry_count() == 1 && latest && latest->archive_index == 1);

    // An opened path stays registered if a later index allocation fails.
    bool registered_failure = false, mounted = false;
    for (int fail = 0; fail < 32 && !mounted; ++fail) {
        kinoko_archive_initialize();
        allocations_before_failure = fail;
        mounted = kinoko_archive_mount(dat.path) != 0;
        allocations_before_failure = -1;
        if (!mounted && kinoko_archive_count == 1) registered_failure = true;
    }
    CHECK(registered_failure && mounted && kinoko_archive_count == 1);
    allocations_before_failure = 0;
    CHECK(!kinoko_archive_insert(entry.c_str(), 0, 0, 1) && allocations_before_failure == -1);
    allocations_before_failure = 0;
    CHECK(!kinoko_reader_open(&reader, entry.c_str()) && !reader && allocations_before_failure == -1);
    // An existing ordinary stream stays ordinary after a DAT is mounted.
    CHECK(kinoko_reader_read_exact(plain,bytes,5) && std::memcmp(bytes,"ABxDE",5)==0);
    kinoko_reader_close(plain); plain=nullptr;
    CHECK(kinoko_reader_open(&reader,"./DATA\\fixture.bin"));
    CHECK(kinoko_reader_size(reader)==length);
    auto* package=reinterpret_cast<KinokoPackageReader*>(reader);
    CHECK(package->entry_offset==offset && package->read_position==offset && package->xor_key==key);
    kinoko_archive_count=0;
    CHECK(kinoko_reader_read_exact(reader,bytes,2) && std::memcmp(bytes,"HE",2)==0);
    CHECK(!kinoko_reader_read_exact(reader,bytes,4) && package->read_position==offset+2);
    CHECK(kinoko_reader_seek_relative(reader,1));
    CHECK(kinoko_reader_read_exact(reader,bytes,2) && std::memcmp(bytes,"LO",2)==0);
    CHECK(!kinoko_reader_seek_relative(reader,1));
    // Explicitly pin the original virtual seek quirk; guarded loader skips above
    // remain absolute. FILE_END subtracts distance instead of adding it.
    CHECK(kinoko_reader_seek(reader,1,KINOKO_FILE_END)==4 && package->read_position==4);
    CHECK(kinoko_file_seek(reader->handle,0,KINOKO_FILE_CURRENT)==offset+4);
    CHECK(kinoko_reader_seek(reader,2,KINOKO_FILE_BEGIN)==2);
    CHECK(kinoko_file_seek(reader->handle,0,KINOKO_FILE_CURRENT)==offset+2);
    CHECK(kinoko_reader_seek(reader,1,KINOKO_FILE_CURRENT)==3);
    CHECK(package->read_position==3);
    kinoko_archive_count=1;
    CHECK(kinoko_reader_open(&reader,"data/fixture.bin"));
    CHECK(kinoko_reader_read(reader,bytes,8) && reader->transferred==5);
    CHECK(std::memcmp(bytes,"HELLO",5)==0);
    CHECK(!kinoko_reader_read(reader,bytes,1));
    CHECK(kinoko_reader_open(&reader,"./DATA\\FIXTURE.BIN"));
    CHECK(kinoko_reader_read(reader,bytes,5) && std::memcmp(bytes,"HELLO",5)==0);
    CHECK(!kinoko_reader_open(&reader,"data/missing.bin") && reader==nullptr);
    // Exercise unsigned DAT offsets without allocating or writing a giant
    // archive: a successful seek beyond this fixture must read EOF, never its
    // header. Archive registration intentionally permits these out-of-file slots.
    for (const uint32_t high_offset : std::array<uint32_t,2>{0x80000000u,UINT32_MAX-length}) {
        CHECK(kinoko_archive_insert("data/high-offset.bin",0,high_offset,length));
        CHECK(kinoko_reader_open(&reader,"data/high-offset.bin"));
        auto* high_package=reinterpret_cast<KinokoPackageReader*>(reader);
        CHECK(high_package->entry_offset==high_offset && high_package->read_position==high_offset);
        CHECK(kinoko_file_seek(reader->handle,0,KINOKO_FILE_CURRENT)==high_offset);
        char sentinel='x';
        CHECK(!kinoko_reader_read(reader,&sentinel,1) && reader->transferred==0 && sentinel=='x');
        CHECK(kinoko_reader_seek_relative(reader,1) && high_package->read_position==high_offset+1u);
        CHECK(kinoko_file_seek(reader->handle,0,KINOKO_FILE_CURRENT)==high_offset+1u);
        CHECK(!kinoko_reader_read_exact(reader,&sentinel,1) && sentinel=='x');
        CHECK(kinoko_file_seek(reader->handle,0,KINOKO_FILE_CURRENT)==high_offset+1u);
    }
    kinoko_reader_close(reader); reader=nullptr;
    auto mod=retained_fixture("mod-archive");std::filesystem::create_directories(mod/"assets/data");
    std::ofstream(mod/"assets/data/fixture.bin",std::ios::binary)<<"MOD";
    std::ofstream(mod/"assets/data/new.bin",std::ios::binary)<<"NEW";
    std::ofstream(mod/"catalog.tsv",std::ios::binary)<<"KINOKOMODS1\nM\ttest\t1\t"<<kinoko::mods::sha256("test")<<"\nF\tdata/fixture.bin\t"<<kinoko::mods::sha256("MOD")<<"\nF\tdata/new.bin\t"<<kinoko::mods::sha256("NEW")<<"\n";
    std::string error;CHECK(kinoko::mods::load(mod/"catalog.tsv",error));
    CHECK(kinoko_reader_open(&reader,"data/fixture.bin") && kinoko_reader_size(reader)==3);
    CHECK(kinoko_reader_read_exact(reader,bytes,3) && std::memcmp(bytes,"MOD",3)==0);
    CHECK(kinoko_reader_open(&reader,"data/new.bin") && kinoko_reader_size(reader)==3);
    CHECK(kinoko_reader_read_exact(reader,bytes,3) && std::memcmp(bytes,"NEW",3)==0);
    kinoko_reader_close(reader);reader=nullptr;kinoko::mods::clear();
    CHECK(!kinoko_reader_open(&reader,"data/new.bin"));
    CHECK(kinoko_reader_open(&reader,"data/fixture.bin"));
    CHECK(kinoko_reader_read_exact(reader,bytes,5) && std::memcmp(bytes,"HELLO",5)==0);
    kinoko_reader_close(reader);reader=nullptr;
    kinoko_archive_initialize();
    return 0;
}
