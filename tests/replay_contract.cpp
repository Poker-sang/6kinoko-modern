#include "kinoko/replay.hpp"
#include "kinoko/runtime_clock.h"
#include <sstream>
#include <cstdio>
#include <limits>
#include <stdexcept>
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"replay contract line %d\n",__LINE__);return 1;}}while(0)
int main() {
    using namespace kinoko::replay;
    const std::string identity(64,'a');
    std::stringstream stream(std::ios::in|std::ios::out|std::ios::binary);
    Writer writer(stream,identity);Frame a;
    a.actions.held[kinoko::input::Jump]=2;a.actions.held[kinoko::input::Door]=3;
    a.actions.held[kinoko::input::MenuUp] = std::numeric_limits<int32_t>::min();
    a.actions.released[kinoko::input::Attack]=1;
    a.legacy.x=-13;a.legacy.y=std::numeric_limits<int32_t>::min();a.legacy.buttons[0]=9;a.legacy.digits[8]=4;
    a.random_before=1;a.random_after=0xdeadbeef;a.checkpoint=0x1234567887654321ull;a.clock=1000;
    writer.append(a);Frame b=a;b.clock=1016;b.actions.held[kinoko::input::Jump]=0;b.checkpoint++;
    std::istringstream prefix(stream.str(),std::ios::binary);std::stringstream exported;
    writer.snapshot(prefix,exported);Reader snapshot(exported,identity);CHECK(snapshot.count()==1 && writer.count()==1);
    Frame saved;CHECK(snapshot.next(saved) && same_checkpoint(saved,a));
    writer.append(b);writer.finish();
    const auto encoded=stream.str();CHECK(encoded.size()==80+2*208+17);
    CHECK(static_cast<unsigned char>(encoded[8])==1 && static_cast<unsigned char>(encoded[12])==19);
    Reader reader(stream,identity);CHECK(reader.count()==2);Frame read;
    CHECK(reader.next(read) && read.legacy.x==-13 && read.legacy.y==std::numeric_limits<int32_t>::min());
    CHECK(read.legacy.digits[8]==4 && read.actions.held[kinoko::input::Jump]==2 && same_checkpoint(read,a));
    KinokoActionState state{};kinoko::input::publish(read.actions,state);
    CHECK(state.published[kinoko::input::Door]==-3 && state.released[kinoko::input::Attack]==1);
    CHECK(state.published[kinoko::input::Count + 3] == std::numeric_limits<int32_t>::min());
    kinoko::input::Sample sample;
    sample.y = read.legacy.y;
    CHECK(kinoko::input::legacy_count(kinoko::input::Up, sample) == std::numeric_limits<int32_t>::min());
    // Script suppression must not reset the persistent held counter.
    state.published[kinoko::input::Jump]=0;CHECK(state.held[kinoko::input::Jump]==2);
    CHECK(reader.next(read) && same_checkpoint(read,b));CHECK(!reader.next(read));
    read.random_after++;CHECK(!same_checkpoint(read,b));read=b;read.checkpoint++;CHECK(!same_checkpoint(read,b));
    auto rejects=[&](const std::string& data,const std::string& id) {
        try {std::istringstream input(data,std::ios::binary);Reader bad(input,id);return false;}catch(const std::exception&){return true;}
    };
    CHECK(rejects(encoded,std::string(64,'b')));
    for(size_t size:{size_t(0),size_t(7),size_t(79),size_t(81),encoded.size()-1})CHECK(rejects(encoded.substr(0,size),identity));
    for(size_t offset:{size_t(0),size_t(8),size_t(12),size_t(80),size_t(81),size_t(101),encoded.size()-2}) {
        auto damaged=encoded;damaged[offset]^=1;CHECK(rejects(damaged,identity));
    }
    CHECK(rejects(encoded+"trailing",identity));
    // Both streams validate independently. A later replacement of the
    // second frame must be detected before overwriting the caller's output.
    std::stringstream changed;
    Writer replacement(changed, identity);
    replacement.append(a);
    replacement.append(a);
    replacement.finish();
    Reader valid_replacement(changed, identity);
    CHECK(valid_replacement.count() == 2 && changed.str().size() == encoded.size());
    std::istringstream mutable_input(encoded, std::ios::binary);
    Reader verified(mutable_input, identity);
    CHECK(verified.next(read) && same_checkpoint(read, a));
    const auto position = mutable_input.tellg();
    mutable_input.str(changed.str());
    mutable_input.seekg(position);
    read = b;
    bool rejected_change = false;
    try { verified.next(read); }
    catch (const std::runtime_error&) { rejected_change = true; }
    CHECK(rejected_change && same_checkpoint(read, b));

    std::stringstream many, snapshot_bytes;
    Writer long_writer(many, identity);
    for (int i = 0; i < 316; ++i) long_writer.append(a);
    std::istringstream long_prefix(many.str(), std::ios::binary);
    long_writer.snapshot(long_prefix, snapshot_bytes);
    long_writer.finish();
    CHECK(snapshot_bytes.str().size() > 65536 && snapshot_bytes.str() == many.str());
    kinoko_simulation_enable(1);CHECK(kinoko_simulation_milliseconds()==1000);
    kinoko_simulation_frame(59);CHECK(kinoko_simulation_milliseconds()==1983);
    kinoko_simulation_frame(60);CHECK(kinoko_simulation_milliseconds()==2000);
    kinoko_simulation_frame(3600);CHECK(kinoko_simulation_milliseconds()==61000);
    kinoko_simulation_enable(0);
    std::puts("Replay wire, integrity, independent publication, desync and clock checks passed");return 0;
}
