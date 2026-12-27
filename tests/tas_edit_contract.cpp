#include "kinoko/tas_edit_plan.hpp"
#include "kinoko/replay.hpp"
#include "kinoko/tas_bridge.hpp"
#include "kinoko/runtime_options.hpp"
#include "kinoko/runtime_clock.h"
#include "../src/platform/tas_window_shortcuts.hpp"
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <iostream>
#include <chrono>
#include <future>
#include <thread>
#include <atomic>
int main(){
 try {
    auto wire=[](uint32_t first,uint32_t mask){std::string s="KTASED01";auto word=[&](uint32_t n){for(int i=0;i<4;++i)s+=char(n>>(i*8));};word(3);word(first);word(0);word(mask);word(0);return s;};
    auto check=[](bool ok){if(!ok)throw std::runtime_error("TAS edit contract failed");};
    auto bytes=wire(1,16);std::istringstream good(bytes);kinoko::tas::EditPlan p;p.read(good);check(p.first==1&&p.masks[1]==16);
    for(auto bad:{bytes.substr(0,3),bytes.substr(0,bytes.size()-1),bytes+"x",wire(3,0),wire(0,1u<<19)}){
        bool rejected=false;try{std::istringstream in(bad);p.read(in);}catch(const std::exception&){rejected=true;}check(rejected);
        check(p.first == 1 && p.source_count == 3 && p.masks == std::vector<uint32_t>{0, 16, 0});
    }
    namespace fs=std::filesystem;
    auto root=fs::current_path()/"Testing"/("tas-edits-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));fs::create_directories(root);
    std::vector<std::string> args={"contract","--save-dir",root.u8string(),"--replay",(root/"source.krec").u8string(),"--replay-status",(root/"status").u8string(),"--replay-identity",std::string(64,'a'),"--tas-dir",root.u8string(),"--tas-output",(root/"out.krec").u8string()};
    args.emplace_back("--tas-window");
    std::vector<char*> av;for(auto& a:args)av.push_back(a.data());std::string error;check(kinoko::runtime::parse_options(int(av.size()),av.data(),error));
    {std::ofstream out(root/"edit.bin",std::ios::binary);out<<bytes;}
    kinoko::tas::start();check(kinoko::tas::boundary(0,3,false));check(!kinoko::tas::take_control());
    {std::ofstream out(root/"command.txt");out<<"1 target 3";}
    kinoko::tas::completed(1);check(kinoko::tas::boundary(1,3,false));check(kinoko::tas::take_control());
    check(kinoko::tas::boundary(1,3,true));check(kinoko::tas::input_mask()==16);
    kinoko::tas::completed(2);check(kinoko::tas::boundary(2,3,true));check(kinoko::tas::input_mask()==0);
    {std::ofstream out(root/"command.txt");out<<"2 stop 0";}
    check(!kinoko::tas::boundary(3,3,true));
    {std::ofstream out(root/"edit.bin",std::ios::binary);out<<wire(0,16);}
    {std::ofstream out(root/"command.txt");out<<"1 target 1";}
    kinoko::tas::start();check(kinoko::tas::boundary(0,3,false));check(kinoko::tas::take_control());
    {std::ofstream out(root/"command.txt");out<<"2 speed 25";}
    check(kinoko::tas::boundary(0,3,true));check(kinoko::tas::frame_interval_ns()==100000000000ull/(60*25));
    {std::ofstream out(root/"command.txt");out<<"3 speed 400";}
    check(kinoko::tas::boundary(0,3,true));check(kinoko::tas::frame_interval_ns()==100000000000ull/(60*400));
    kinoko_simulation_enable(1);kinoko_simulation_frame(17);auto clock=kinoko_simulation_milliseconds();kinoko::tas::pace_frame();check(kinoko_simulation_milliseconds()==clock);kinoko_simulation_enable(0);
    auto variable=[](uint32_t size,uint32_t first,uint32_t source){std::string result="KTASED02";auto word=[&](uint32_t number){for(int byte=0;byte<4;++byte)result+=char(number>>(8*byte));};word(size);word(first);word(source);for(uint32_t frame=0;frame<size;++frame)word(0);return result;};
    for(auto plan:{variable(2,1,3),variable(5,3,3)}){std::istringstream stream(plan);kinoko::tas::EditPlan parsed;parsed.read(stream);check(parsed.source_count==3);}
    bool invalid=false;try{std::istringstream stream(variable(5,4,3));kinoko::tas::EditPlan parsed;parsed.read(stream);}catch(const std::exception&){invalid=true;}check(invalid);
    fs::remove(root/"edit.bin");
    auto command=[&](const char* text){std::ofstream out(root/"command.txt");out<<text;};
    auto wait=[&](auto ready){const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(3);while(!ready() && std::chrono::steady_clock::now()<until)std::this_thread::sleep_for(std::chrono::milliseconds(1));return ready();};
    for(bool cancel:{false,true}) {
        static std::atomic<int> flushes{0};flushes=0;
        kinoko::tas::set_flush_handler([]{++flushes;});
        command("1 seek 3");kinoko::tas::start();check(kinoko::tas::boundary(0,3,false));
        check(kinoko::tas::fast_seeking() && !kinoko::tas::publish_preview(2) && kinoko::tas::publish_preview(3));
        kinoko_simulation_enable(1);kinoko_simulation_frame(17);const auto simulation_clock=kinoko_simulation_milliseconds();
        const auto begin=std::chrono::steady_clock::now();for(int i=0;i<60;++i)kinoko::tas::pace_frame();
        check(std::chrono::steady_clock::now()-begin<std::chrono::milliseconds(200));
        check(kinoko_simulation_milliseconds()==simulation_clock);kinoko_simulation_enable(0);
        const uint64_t frame=cancel?2:3;kinoko::tas::completed(frame);
        const uint32_t pixel=0xff123456;
        if(cancel)command("2 pause 0");else kinoko::tas::image(frame,1,1,&pixel);
        auto paused=std::async(std::launch::async,[&]{while(kinoko::tas::boundary(frame,3,false))std::this_thread::yield();return false;});
        bool requested=true;
        if(cancel){requested=wait([&]{return kinoko::tas::requested_preview()==frame;});kinoko::tas::image(frame,1,1,&pixel);}
        const bool restored=wait([&]{return !kinoko::tas::fast_seeking();});
        const bool flushed=wait([&]{return flushes.load()>0;});
        command("3 stop 0");
        if(!requested || !restored)kinoko::tas::shutdown();
        check(!paused.get() && requested && restored && flushed);
        kinoko::tas::set_flush_handler(nullptr);
        check(kinoko::tas::requested_preview()==0 && kinoko::tas::publish_preview(frame));
    }
    auto contents = [](const fs::path& path) {
        std::ifstream input(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), {});
    };
    const auto last_state = contents(root / "state.txt");
    check(!last_state.empty() && fs::create_directory(root / "state.tmp"));
    command("1 target 1");
    kinoko::tas::start();
    bool rejected_state = false;
    try { kinoko::tas::boundary(0, 3, false); }
    catch (const std::runtime_error& e) { rejected_state = std::string(e.what()) == "Cannot publish TAS state"; }
    check(rejected_state && contents(root / "state.txt") == last_state);
    kinoko::tas::shutdown();
    fs::rename(root / "state.tmp", root / "blocked-state");

    const auto last_image = contents(root / "image.rgba");
    check(!last_image.empty() && fs::create_directory(root / "image.tmp"));
    command("1 seek 2");
    kinoko::tas::start();
    check(kinoko::tas::boundary(0, 3, false));
    kinoko::tas::completed(2);
    const uint32_t pixel = 0xff012345;
    kinoko::tas::image(2, 1, 1, &pixel);
    auto failed_preview = std::async(std::launch::async, [] {
        try { kinoko::tas::boundary(2, 3, false); }
        catch (const std::runtime_error& e) { return std::string(e.what()) == "Cannot publish TAS preview"; }
        return false;
    });
    if (failed_preview.wait_for(std::chrono::seconds(3)) != std::future_status::ready) kinoko::tas::shutdown();
    check(failed_preview.get() && contents(root / "image.rgba") == last_image);
    kinoko::tas::shutdown();
    fs::rename(root / "image.tmp", root / "blocked-image");

    // A snapshot leaves the worker to export the file. Takeover similarly
    // re-enters the same frame in live mode. F9/F10 during either transition
    // must not overwrite the acknowledgement before the editor polls.
    uint64_t command_id = 6;
    for (const std::string verb : {"takeover", "snapshot", "pause"}) {
        const auto request = std::to_string(++command_id) + " " + verb + " 0";
        command(request.c_str());
        kinoko::tas::start();
        kinoko::tas::completed(2);
        const auto state_path = root / "state.txt";
        fs::remove(state_path);
        if (verb != "pause") {
            check(kinoko::tas::boundary(2, 5, verb == "snapshot"));
            check(kinoko::tas::take_snapshot_request() == (verb == "snapshot"));
            check(kinoko::tas::take_control() == (verb == "takeover"));
            check(!fs::exists(state_path)); // The runtime has not completed the request yet.
        }
        kinoko::tas::update_window_shortcuts({verb == "snapshot", verb != "snapshot", false});
        static std::atomic<bool> flushed;
        flushed = false;
        kinoko::tas::set_flush_handler([] {
            // A second key can arrive while the paused prefix is being flushed.
            kinoko::tas::update_window_shortcuts({});
            kinoko::tas::update_window_shortcuts({true, false, false});
            flushed = true;
        });
        auto resumed = std::async(std::launch::async, [] { return kinoko::tas::boundary(2, 5, true); });
        const bool published = wait([&] { return flushed && fs::exists(state_path); });
        // Delay only the reader for two editor polling intervals. Never read
        // state before this point, even if it is briefly visible.
        const bool paused = published && resumed.wait_for(std::chrono::milliseconds(20)) == std::future_status::timeout;
        std::string state;
        std::getline(std::ifstream(state_path), state);
        if (paused) {
            kinoko::tas::update_window_shortcuts({});
            kinoko::tas::update_window_shortcuts({true, false, false});
        }
        if (!paused || resumed.wait_for(std::chrono::seconds(3)) != std::future_status::ready) kinoko::tas::shutdown();
        const bool advanced = resumed.get();
        kinoko::tas::set_flush_handler(nullptr);
        check(advanced && paused && state == "KTAS1 " + std::to_string(command_id) + " 2 5 live-paused");
    }

    const auto limit = kinoko::replay::maximum_frames;
    for (bool live : {true, false}) {
        const auto total = live ? 0 : limit;
        command("1 run 0");
        kinoko::tas::start();
        kinoko::tas::completed(limit - 1);
        check(kinoko::tas::boundary(limit - 1, total, live));
        kinoko::tas::completed(limit);
        auto paused = std::async(std::launch::async, [=] { return kinoko::tas::boundary(limit, total, live); });
        const auto acknowledged = [&](uint64_t sequence) {
            return wait([&] {
                std::ifstream state(root / "state.txt");
                std::string magic, phase;
                uint64_t id, frames, length;
                return (state >> magic >> id >> frames >> length >> phase) && magic == "KTAS1" &&
                    id == sequence && frames == limit && length == total && phase == (live ? "live-paused" : "paused");
            });
        };
        const bool at_limit = acknowledged(1);
        if (live) {
            std::ofstream out(root / "command.txt");
            out << "2 target " << limit + 1;
        } else {
            command("2 takeover 0");
        }
        const bool still_paused = acknowledged(2);
        if (live) {
            std::ofstream out(root / "command.txt");
            out << "3 seek " << limit + 1;
        } else {
            command("3 run 0");
        }
        const bool bounded = acknowledged(3);
        command("4 snapshot 0");
        if (paused.wait_for(std::chrono::seconds(3)) != std::future_status::ready) kinoko::tas::shutdown();
        check(paused.get() && at_limit && still_paused && bounded && kinoko::tas::take_snapshot_request());
        check(!kinoko::tas::take_control());
    }
    kinoko::tas::shutdown();
    std::cout<<"PASS edit plan validation, takeover, exact masks and recording limits\n";
    return 0;
 }catch(const std::exception& e){std::cerr<<e.what();return 1;}
}
