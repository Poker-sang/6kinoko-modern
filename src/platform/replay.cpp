#include "kinoko/replay.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace kinoko::replay {
namespace {
constexpr char magic[8]={'K','I','N','O','R','P','L','1'};
constexpr size_t payload_size=191;
constexpr size_t header_size=8+4+4+64;
constexpr size_t frame_size=1+8+payload_size+8; // tag, index, payload, checksum
using Bytes=std::vector<uint8_t>;
using FrameBody = std::array<uint8_t, 8 + payload_size>;
void require(bool ok,const char* message) {if(!ok)throw std::runtime_error(message);}
void put(Bytes& out,uint64_t n,int size) {for(int i=0;i<size;++i)out.push_back(static_cast<uint8_t>(n>>(8*i)));}
template<size_t N>
uint64_t get(const std::array<uint8_t, N>& in, size_t& at, size_t size) {
    require(at + size <= in.size(), "Truncated replay field");
    uint64_t value = 0;
    for (size_t i = 0; i < size; ++i) value |= uint64_t(in[at++]) << (8 * i);
    return value;
}
template<class Buffer>
uint64_t hash(const Buffer& bytes, uint64_t h = 14695981039346656037ull) {
    for (auto byte : bytes) h = (h ^ byte) * 1099511628211ull;
    return h;
}
void write(std::ostream& out,const Bytes& bytes) {
    out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());require(bool(out),"Cannot write replay");
}
void read_exact(std::istream& in, uint8_t* bytes, size_t size) {
    in.read(reinterpret_cast<char*>(bytes), static_cast<std::streamsize>(size));
    require(bool(in), "Truncated replay (recording was not finalized)");
}
template<size_t N>
std::array<uint8_t, N> read(std::istream& in) {
    std::array<uint8_t, N> bytes;
    read_exact(in, bytes.data(), bytes.size());
    return bytes;
}
void write_footer(std::ostream& out, uint64_t count, uint64_t chain) {
    Bytes footer{0};
    put(footer, count, 8);
    put(footer, chain, 8);
    write(out, footer);
    out.flush();
    require(bool(out), "Cannot finalize replay");
}
Bytes encode(const Frame& f) {
    Bytes b;
    for(auto n:f.actions.held)put(b,static_cast<uint32_t>(n),4);
    for(auto n:f.actions.released)put(b,n,1);
    put(b,static_cast<uint32_t>(f.legacy.x),4);put(b,static_cast<uint32_t>(f.legacy.y),4);
    for(auto n:f.legacy.buttons)put(b,static_cast<uint32_t>(n),4);
    for(auto n:f.legacy.released)put(b,n,1);
    for(auto n:f.legacy.digits)put(b,static_cast<uint32_t>(n),4);
    put(b,f.clock,4);put(b,f.random_before,4);put(b,f.random_after,4);put(b,f.checkpoint,8);
    require(b.size()==payload_size,"Replay action schema mismatch");return b;
}
Frame decode(const FrameBody& b) {
    Frame f;
    size_t at = 8; // Skip the validated frame index.
    auto i32=[&] {uint32_t n=static_cast<uint32_t>(get(b,at,4));int32_t result;std::memcpy(&result,&n,4);return result;};
    for(auto& n:f.actions.held)n=i32();
    for(auto& n:f.actions.released){n=static_cast<uint8_t>(get(b,at,1));require(n<=1,"Invalid action release flag");}
    f.legacy.x=i32();f.legacy.y=i32();for(auto& n:f.legacy.buttons)n=i32();
    for(auto& n:f.legacy.released){n=static_cast<uint8_t>(get(b,at,1));require(n<=1,"Invalid legacy release flag");}
    for(auto& n:f.legacy.digits)n=i32();
    f.clock=static_cast<uint32_t>(get(b,at,4));f.random_before=static_cast<uint32_t>(get(b,at,4));
    f.random_after=static_cast<uint32_t>(get(b,at,4));f.checkpoint=get(b,at,8);return f;
}
void identity_ok(const std::string& id) {
    require(id.size()==64 && id.find_first_not_of("0123456789abcdefABCDEF")==id.npos,"Invalid replay session identity");
}
void header(std::istream& in,const std::string& identity) {
    auto b=read<header_size>(in);size_t at=8;
    require(std::memcmp(b.data(),magic,8)==0,"Not a Kinoko replay");
    require(get(b,at,4)==version && get(b,at,4)==input::Count,"Unsupported replay version/action schema");
    require(std::string(b.begin()+at,b.end())==identity,"Replay build/data/save identity differs");
}
struct Record {
    FrameBody body;
    uint64_t checksum;
};
Record record(std::istream& in, uint64_t index) {
    auto body = read<8 + payload_size>(in);
    size_t at = 0;
    require(get(body, at, 8) == index, "Replay frame sequence differs");
    at = 0;
    const auto checksum = get(read<8>(in), at, 8);
    require(checksum == hash(body), "Replay frame checksum differs");
    return {body, checksum};
}
}
Writer::Writer(std::ostream& out,const std::string& identity):out_(out) {
    identity_ok(identity);Bytes b(magic,magic+8);put(b,version,4);put(b,input::Count,4);
    b.insert(b.end(),identity.begin(),identity.end());write(out_,b);
}
void Writer::append(const Frame& f) {
    require(!finished_ && count_<maximum_frames,"Replay recording limit reached");
    Bytes b;put(b,count_,8);auto payload=encode(f);b.insert(b.end(),payload.begin(),payload.end());
    write(out_,Bytes{1});write(out_,b);Bytes digest;put(digest,hash(b),8);write(out_,digest);
    chain_=hash(b,chain_);++count_;
}
void Writer::finish() {
    require(!finished_,"Replay already finalized");
    write_footer(out_, count_, chain_);
    finished_=true;
}
void Writer::snapshot(std::istream& prefix,std::ostream& destination) {
    require(!finished_,"Replay already finalized");out_.flush();require(bool(out_),"Cannot flush replay snapshot");
    uint64_t remaining=header_size+count_*frame_size;
    Bytes block(static_cast<size_t>(std::min<uint64_t>(remaining, 65536)));
    while (remaining) {
        if (remaining < block.size()) block.resize(static_cast<size_t>(remaining));
        read_exact(prefix, block.data(), block.size());
        write(destination, block);
        remaining -= block.size();
    }
    write_footer(destination, count_, chain_);
}
Reader::Reader(std::istream& in,const std::string& identity):in_(in) {
    identity_ok(identity);header(in_,identity);uint64_t chain=14695981039346656037ull;
    for(;;) {
        const auto tag = read<1>(in_)[0];
        if(tag==0) {
            const auto footer = read<16>(in_);
            size_t at = 0;
            require(get(footer, at, 8) == count() && get(footer, at, 8) == chain, "Replay footer differs");
            require(in_.peek() == std::char_traits<char>::eof() && !in_.bad(), "Trailing or unreadable replay data");
            break;
        }
        require(tag == 1 && count() < maximum_frames, "Invalid replay frame tag/count");
        const auto frame = record(in_, count());
        decode(frame.body);
        chain = hash(frame.body, chain);
        checksums_.push_back(frame.checksum);
    }
    in_.clear();in_.seekg(header_size);require(bool(in_),"Replay stream is not seekable");
}
bool Reader::next(Frame& f) {
    if (index_ == checksums_.size()) return false;
    require(read<1>(in_)[0] == 1, "Replay changed while playing");
    const auto frame = record(in_, index_);
    // A replacement may carry a valid checksum of its own.
    require(frame.checksum == checksums_[index_], "Replay changed while playing");
    f = decode(frame.body);
    ++index_;
    return true;
}
bool same_checkpoint(const Frame& a,const Frame& b) {
    return a.clock==b.clock && a.random_before==b.random_before && a.random_after==b.random_after && a.checkpoint==b.checkpoint;
}
}
