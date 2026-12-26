#include "kinoko/replay_runtime.hpp"
#include "kinoko/exclusive_output.hpp"
#include "kinoko/tas_bridge.hpp"
#include "kinoko/replay.hpp"
#include <future>
#include <thread>
#include "kinoko/runtime_options.hpp"
#include "kinoko/game_host.h"
#include "kinoko/game_runtime.h"
#include "kinoko/actor_records.hpp"
#include <vector>
#include "kinoko/map_manager_records.hpp"
#include "kinoko/input_manager.h"
#include "kinoko/actor_priority.h"
#include <SDL3/SDL.h>
#include <squirrel.h>
#include <sqstdmath.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cfenv>
namespace {
KinokoInputManager input_manager{};
kinoko::camera::Record camera{};
kinoko::map::ManagerRecord map{};
kinoko::actor::ManagerPrefix actors{};
kinoko::actor::ActorRecord actor{};
KinokoGameObjects objects{&input_manager,reinterpret_cast<KinokoActorManager*>(&actors),
    reinterpret_cast<KinokoCamera*>(&camera),reinterpret_cast<KinokoMapManager*>(&map)};
int errors=0;
void report(const char* message){++errors;std::fprintf(stderr,"Expected/observed replay error: %s\n",message);}
}
extern "C" {
SQVM* kinoko_primary_vm=nullptr;
KinokoGameMasks kinoko_game_masks{-1,-1};
const KinokoGameObjects* kinoko_game_objects(){return &objects;}
void kinoko_trace(const char*){}
void kinoko_trace_i32(const char*,int32_t){}
}
namespace {
bool evaluate(const char* script) {
    auto* vm=kinoko_primary_vm;const auto top=sq_gettop(vm);
    bool ok=SQ_SUCCEEDED(sq_compilebuffer(vm,script,strlen(script),"replay-fixture",SQTrue));
    if(ok){sq_pushroottable(vm);ok=SQ_SUCCEEDED(sq_call(vm,1,SQFalse,SQTrue));}
    sq_settop(vm,top);return ok;
}
bool reset() {
    camera={};input_manager={};actor={};actor.id=7;actor.pool_handle=42;
    if(actors.actors.head)kinoko_priority_clear(&actors.actors);else kinoko_priority_construct(&actors.actors);
    kinoko_actor_priority_insert(&actors.actors,reinterpret_cast<KinokoActor*>(&actor));
    if(kinoko_primary_vm)sq_close(kinoko_primary_vm);
    kinoko_primary_vm=sq_open(128);sq_pushroottable(kinoko_primary_vm);
    sqstd_register_mathlib(kinoko_primary_vm);sq_pop(kinoko_primary_vm,1);
    if(!evaluate("srand(1); score <- 0; life <- 3.5; star <- true; playerType <- \"test\"; playerItem <- null; currentMap <- {};"))return false;
    sq_pushroottable(kinoko_primary_vm);sq_newtable(kinoko_primary_vm);
    sq_pushstring(kinoko_primary_vm,"currentTime",-1);sq_pushinteger(kinoko_primary_vm,99);
    sq_newslot(kinoko_primary_vm,-3,SQFalse);
    sq_setdelegate(kinoko_primary_vm,-2);sq_pop(kinoko_primary_vm,1);
    return true;
}
bool parse(std::vector<std::string> arguments) {
    std::vector<char*> argv;
    for (auto& argument : arguments) argv.push_back(argument.data());
    std::string error;
    return kinoko::runtime::parse_options(static_cast<int>(argv.size()), argv.data(), error);
}
std::string status() {const auto& p=kinoko::runtime::options().status;std::ifstream in(p.empty()?std::filesystem::path("replay-status.txt"):p);return {std::istreambuf_iterator<char>(in),{}};}
std::string bytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
}
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"runtime replay contract line %d\n",__LINE__);return 1;}}while(0)
int main() {
    namespace fs=std::filesystem;
    const auto original=fs::current_path();
    const auto root=original/"Testing"/"fixtures"/("replay-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root/"record");fs::current_path(root/"record");
    std::ofstream("session.identity")<<std::string(64,'a');std::ofstream(".replay-session")<<"record";
    SDL_Init(SDL_INIT_EVENTS);kinoko_replay_set_error_handler(report);
    auto* env=SDL_GetEnvironment();SDL_SetEnvironmentVariable(env,"KINOKO_REPLAY_MODE","record",true);
    SDL_UnsetEnvironmentVariable(env, "KINOKO_REPLAY_DETAILS");
    SDL_UnsetEnvironmentVariable(env, "KINOKO_REPLAY_DETAILS_FROM");
    CHECK(reset());
    // Actual first divergent cos operand from the cross-platform game replay.
    // Exercise the registered VM function under the game's upward rounding.
    const auto rounding=std::fegetround();CHECK(std::fesetround(FE_UPWARD)==0);
    uint32_t operand_bits=0x3f5710c4;float operand;std::memcpy(&operand,&operand_bits,4);
    sq_pushroottable(kinoko_primary_vm);sq_pushstring(kinoko_primary_vm,"mathInput",-1);
    sq_pushfloat(kinoko_primary_vm,operand);sq_newslot(kinoko_primary_vm,-3,SQFalse);sq_pop(kinoko_primary_vm,1);
    CHECK(evaluate("mathResult <- cos(mathInput);"));
    sq_pushroottable(kinoko_primary_vm);sq_pushstring(kinoko_primary_vm,"mathResult",-1);
    CHECK(SQ_SUCCEEDED(sq_get(kinoko_primary_vm,-2)));SQFloat math_result;
    CHECK(SQ_SUCCEEDED(sq_getfloat(kinoko_primary_vm,-1,&math_result)));sq_pop(kinoko_primary_vm,2);
    uint32_t result_bits;std::memcpy(&result_bits,&math_result,4);
    CHECK(std::fesetround(rounding)==0);CHECK(result_bits==0x3f2ad9fc);
    CHECK(kinoko_replay_start());
    for(int i=0;i<4;++i) {
        CHECK(kinoko_replay_begin_frame());kinoko::input::Frame actions;
        actions.held[kinoko::input::Jump]=i+1;input_manager.published.buttons[0]=i+1;
        kinoko_replay_input(&input_manager,actions);kinoko::input::publish(actions,input_manager.actions);
        camera.x+=float(actions.held[kinoko::input::Jump]);CHECK(evaluate("score += rand();"));
        kinoko_replay_end_frame();
    }
    CHECK(kinoko_replay_finish());CHECK(errors==0 && status().find("COMPLETED 4 frames")!=std::string::npos);
    {
        // The editor may read an active recording. A competing writer must
        // neither take it over nor truncate the bytes already published.
        const auto file = root / fs::u8path(u8"录制-claim.krec");
        kinoko::io::ExclusiveOutput first(file, std::ios::binary);
        first.write("a\0b", 3).flush();
        CHECK(first && bytes(file) == std::string("a\0b", 3));
        auto other = std::async(std::launch::async, [&] {
            kinoko::io::ExclusiveOutput second(file, std::ios::binary);
            return second.is_open();
        });
        CHECK(!other.get());
        first.put('c');
        first.close();
        CHECK(first && bytes(file) == std::string("a\0bc", 4));
    }
    {
        const auto aborted = root/"aborted-record";
        fs::create_directory(aborted);
        fs::current_path(aborted);
        std::ofstream(".replay-session") << "record";
        const std::string identity(64, 'a');
        std::ofstream("session.identity") << identity;
        CHECK(kinoko_replay_start());
        CHECK(!kinoko_replay_finish(false));
        CHECK(status().find("ABORTED 0 frames") != std::string::npos);
        std::ifstream incomplete("session.krec", std::ios::binary);
        CHECK(incomplete.is_open());
        try {
            kinoko::replay::Reader unexpected(incomplete, identity);
            CHECK(false);
        } catch (const std::runtime_error&) {}
        fs::current_path(root/"record");
    }
    // Reject path aliases before the status stream can truncate a recording.
    {
        const auto recording=root/"record/session.krec",aliases=root/"path-aliases";
        fs::create_directory(aliases);
        const auto original_recording=bytes(recording);CHECK(!original_recording.empty());
        auto arguments=[&](const char* mode,const fs::path& file,const fs::path& log){
            return std::vector<std::string>{"contract","--save-dir",(aliases/"save").u8string(),mode,file.u8string(),
                "--replay-status",log.u8string(),"--replay-identity",std::string(64,'a')};
        };
        for(const char* mode:{"--record","--replay"}) {
            CHECK(!parse(arguments(mode,recording,recording)));
            CHECK(!parse(arguments(mode,recording,recording.parent_path()/"unused/../session.krec")));
        }
        const auto linked=aliases/"linked.krec";
        std::error_code link_error;fs::create_hard_link(recording,linked,link_error);
        if(!link_error) {
            CHECK(!parse(arguments("--replay",recording,linked)));
            CHECK(!parse(arguments("--record",linked,recording)));
        }else std::fprintf(stderr,"Hard-link replay alias check unavailable: %s\n",link_error.message().c_str());
        const auto log=aliases/"status.txt";
        for(const auto& branch:{recording,log}) {
            auto args=arguments("--replay",recording,log);
            args.insert(args.end(),{"--tas-dir",aliases.u8string(),"--tas-output",branch.u8string()});
            CHECK(!parse(args));
        }
        const auto bridge = aliases / "bridge";
        fs::create_directory(bridge);
        auto tas_paths = [&](const fs::path& source, const fs::path& status, const fs::path& output) {
            auto args = arguments("--replay", source, status);
            args.insert(args.end(), {"--tas-dir", bridge.u8string(), "--tas-output", output.u8string()});
            return parse(args);
        };
        const auto branch = aliases / "branch.krec";
        CHECK(!tas_paths(bridge / "capabilities.txt", log, branch));
        CHECK(!tas_paths(bridge / "capabilities.tmp", log, branch));
        CHECK(!tas_paths(recording, bridge / "error.txt", branch));
        CHECK(!tas_paths(recording, bridge / "error.tmp", branch));
        const auto snapshot = bridge / "recording.krec";
        std::ofstream(snapshot, std::ios::binary) << original_recording;
        CHECK(!tas_paths(recording, snapshot, branch));
        CHECK(!tas_paths(recording, bridge / "RECORDING.TMP", branch));
        CHECK(tas_paths(snapshot, log, branch)); // A snapshot may still be a playback input.
        CHECK(!tas_paths(recording, log, bridge / "state.tmp"));
        CHECK(!tas_paths(recording, log, bridge / "STATE.TMP"));
        CHECK(!tas_paths(recording, log, bridge / "shortcut-1.txt"));
        CHECK(tas_paths(recording, aliases / "state.tmp", bridge / "shortcut-notes.txt"));
        if (!link_error) {
            const auto alias = aliases / "snapshot.log";
            CHECK(tas_paths(recording, alias, branch));
            fs::create_hard_link(snapshot, alias);
            CHECK(!kinoko_replay_start() && !kinoko_replay_finish(false));
            CHECK(bytes(snapshot) == original_recording);
            CHECK(!tas_paths(recording, alias, branch));
            // The scratch name may alias an unrelated previous snapshot,
            // even when all active session paths are distinct.
            fs::create_hard_link(snapshot, bridge / "capabilities.tmp");
            CHECK(tas_paths(recording, log, branch));
            CHECK(!kinoko_replay_start() && !kinoko_replay_finish(false));
            CHECK(bytes(snapshot) == original_recording && fs::equivalent(snapshot, bridge / "capabilities.tmp"));
            fs::rename(bridge / "capabilities.txt", bridge / "previous-capabilities.txt");
            fs::create_hard_link(recording, bridge / "capabilities.txt");
            CHECK(!tas_paths(recording, log, branch));
        }
        const auto blocked = aliases / "blocked";
        fs::create_directories(blocked / "capabilities.txt");
        auto blocked_args = arguments("--replay", recording, log);
        blocked_args.insert(blocked_args.end(), {"--tas-dir", blocked.u8string(), "--tas-output", branch.u8string()});
        CHECK(parse(blocked_args));
        CHECK(!kinoko_replay_start());
        CHECK(!kinoko_replay_finish(false));
        CHECK(bytes(blocked / "error.txt").find("Cannot publish TAS capabilities") != std::string::npos);
        CHECK(!fs::exists(branch));
        CHECK(bytes(recording)==original_recording && !fs::exists(log));

        const auto dangling = aliases / "dangling.krec";
        const auto missing = aliases / "unrelated.dat";
        std::error_code symlink_error;
        fs::create_symlink(missing, dangling, symlink_error);
        if (!symlink_error) {
            CHECK(parse(arguments("--record", dangling, aliases / "dangling.log")));
            CHECK(!kinoko_replay_start() && !kinoko_replay_finish(false));
            CHECK(fs::is_symlink(dangling) && !fs::exists(missing));

            const auto scratch = aliases / "linked-scratch";
            fs::create_directory(scratch);
            fs::create_symlink(missing, scratch / "capabilities.tmp");
            auto args = arguments("--replay", recording, log);
            args.insert(args.end(), {"--tas-dir", scratch.u8string(), "--tas-output", branch.u8string()});
            CHECK(parse(args));
            CHECK(!kinoko_replay_start() && !kinoko_replay_finish(false));
            CHECK(fs::is_symlink(scratch / "capabilities.tmp") && !fs::exists(missing));
            CHECK(!fs::exists(scratch / "capabilities.txt") && !fs::exists(branch));
        }

        // A diagnostic path is resolved after startup changes the working directory.
        CHECK(parse(arguments("--replay", recording, log)));
        for (const auto& details : {fs::path("session.krec"), linked}) {
            if (details == linked && link_error) continue;
            CHECK(SDL_SetEnvironmentVariable(env, "KINOKO_REPLAY_DETAILS", details.u8string().c_str(), true));
            const int prior = errors;
            CHECK(!kinoko_replay_start());
            CHECK(!kinoko_replay_finish(false));
            CHECK(errors == prior + 1 && status().find("Replay details must differ") != std::string::npos);
            CHECK(bytes(recording) == original_recording);
        }
        SDL_UnsetEnvironmentVariable(env, "KINOKO_REPLAY_DETAILS");

        // A record session ignores tas_output and may name its recording there.
        const auto fresh=aliases/"fresh.krec";
        auto args=arguments("--record",fresh,log);
        args.insert(args.end(),{"--tas-dir",aliases.u8string(),"--tas-output",fresh.u8string()});
        CHECK(parse(args));CHECK(parse({"contract"}));
    }
    for(int scenario=0;scenario<3;++scenario) {
        const auto run=root/("play-"+std::to_string(scenario));fs::create_directory(run);
        // Replay reads the original recording in place, independent of cwd.
        fs::current_path(original);
        std::vector<std::string> arguments={"contract","--save-dir",run.u8string(),"--replay",(root/"record/session.krec").u8string(),
            "--replay-status",(run/"replay-status.txt").u8string(),"--replay-identity",std::string(64,'a')};
        CHECK(parse(arguments));
        SDL_UnsetEnvironmentVariable(env,"KINOKO_REPLAY_MODE");
        CHECK(reset() && kinoko_replay_start());const int prior_errors=errors;
        for(int i=0;i<4;++i) {
            CHECK(kinoko_replay_begin_frame());kinoko::input::Frame live;live.held[kinoko::input::Jump]=99;
            input_manager.published.buttons[0]=77;
            kinoko_replay_input(&input_manager,live);kinoko::input::publish(live,input_manager.actions);
            CHECK(live.held[kinoko::input::Jump]==i+1 && input_manager.published.buttons[0]==i+1);
            camera.x+=float(live.held[kinoko::input::Jump]);CHECK(evaluate("score += rand();"));
            if(i==2 && scenario==1)actor.x+=1; // Physical-state divergence.
            if(i==2 && scenario==2)CHECK(evaluate("rand();")); // RNG-only divergence.
            kinoko_replay_end_frame();
            if(i==2 && scenario){CHECK(!kinoko_replay_begin_frame());break;}
        }
        CHECK(kinoko_replay_finish() == (scenario == 0));
        CHECK(scenario ? (errors==prior_errors+1 && status().find("FAILED at frame 2")!=std::string::npos):
            (errors==prior_errors && status().find("COMPLETED 4 frames")!=std::string::npos));
    }
    // The final state is an acknowledgement. Distinguish an aborted session
    // from a completed recording whose acknowledgement cannot be published.
    for (bool started : {false, true}) {
        const auto run = root / (started ? "finish-error" : "abort");
        fs::create_directory(run);
        const auto recording = run / "branch.krec";
        CHECK(parse({"contract", "--save-dir", run.u8string(), "--record", recording.u8string(),
                     "--replay-status", (run / "status.txt").u8string(), "--replay-identity", std::string(64, 'a'),
                     "--tas-dir", run.u8string(), "--tas-output", recording.u8string()}));
        CHECK(reset() && kinoko_replay_start() && kinoko_replay_begin_frame());
        kinoko_replay_end_frame();
        if (started) fs::create_directory(run / "state.tmp");
        CHECK(!kinoko_replay_finish(started));
        CHECK(bytes(run / "error.txt").find(started ? "Cannot publish final TAS state" : "TAS session aborted")
              != std::string::npos);
        CHECK(bytes(run / "state.txt").find("finished") == std::string::npos);
        CHECK(status().find(started ? "FAILED 1 frames" : "ABORTED 1 frames") != std::string::npos);
    }
    // A snapshot must not truncate an active stream even with a custom --record path.
    {
        const auto run = root / "snapshot-conflict";
        fs::create_directory(run);
        const auto recording = run / "recording.tmp";
        CHECK(parse({"contract", "--save-dir", run.u8string(), "--record", recording.u8string(),
                     "--replay-status", (run / "status.txt").u8string(), "--replay-identity", std::string(64, 'a'),
                     "--tas-dir", run.u8string(), "--tas-output", recording.u8string()}));
        CHECK(reset() && kinoko_replay_start());
        std::ofstream(run / "command.txt") << "1 snapshot 0\n";
        CHECK(!kinoko_replay_begin_frame());
        CHECK(!kinoko_replay_finish(false));
        CHECK(status().find("Replay snapshot must differ") != std::string::npos);
        CHECK(fs::file_size(recording) == 80 && !fs::exists(run / "recording.krec"));
    }
    // Neither a details log nor a replaced live prefix may overwrite a valid snapshot.
    for (bool log_conflict : {true, false}) {
        const auto run = root / (log_conflict ? "snapshot-log" : "snapshot-changed");
        fs::create_directory(run);
        const auto recording = run / "live.krec";
        const auto saved = run / "recording.krec";
        const auto previous = bytes(root / "record/session.krec");
        std::ofstream(saved, std::ios::binary) << previous;
        CHECK(parse({"contract", "--save-dir", run.u8string(), "--record", recording.u8string(),
                     "--replay-status", (run / "status.txt").u8string(), "--replay-identity", std::string(64, 'a'),
                     "--tas-dir", run.u8string(), "--tas-output", recording.u8string()}));
        CHECK(reset());
        if (log_conflict) {
            CHECK(SDL_SetEnvironmentVariable(env, "KINOKO_REPLAY_DETAILS", saved.u8string().c_str(), true));
            CHECK(!kinoko_replay_start());
            SDL_UnsetEnvironmentVariable(env, "KINOKO_REPLAY_DETAILS");
        } else {
            CHECK(kinoko_replay_start() && kinoko_replay_begin_frame());
            kinoko_replay_end_frame();
            std::fstream changed(recording, std::ios::in | std::ios::out | std::ios::binary);
            changed.seekp(16); // First identity byte, leaving the frame and file length intact.
            changed.put('b');
            changed.close();
            CHECK(changed);
            std::ofstream(run / "command.txt") << "1 snapshot 0\n";
            CHECK(!kinoko_replay_begin_frame());
        }
        CHECK(!kinoko_replay_finish(false));
        CHECK(status().find(log_conflict ? "Replay details must differ" : "identity differs") != std::string::npos);
        CHECK(!previous.empty() && bytes(saved) == previous);
    }
    // TAS branch: validate two source frames, pause, take over and release jump.
    const auto tas=root/"tas";fs::create_directory(tas);
    std::vector<std::string> args={"contract","--save-dir",tas.u8string(),"--replay",(root/"record/session.krec").u8string(),
        "--replay-status",(tas/"status.txt").u8string(),"--replay-identity",std::string(64,'a'),"--tas-dir",tas.u8string(),"--tas-output",(tas/"branch.krec").u8string()};
    CHECK(parse(args));
    CHECK(reset() && kinoko_replay_start());
    std::ofstream(tas/"command.txt")<<"1 seek 2\n";
    for(int i=0;i<2;++i){CHECK(kinoko_replay_begin_frame());kinoko::input::Frame action;
        kinoko_replay_input(&input_manager,action);camera.x+=float(action.held[kinoko::input::Jump]);CHECK(evaluate("score += rand();"));
        const auto stack_top=sq_gettop(kinoko_primary_vm);sq_throwerror(kinoko_primary_vm,"preserved checkpoint error");
        kinoko_replay_end_frame();CHECK(sq_gettop(kinoko_primary_vm)==stack_top);
        sq_getlasterror(kinoko_primary_vm);const char* last_error=nullptr;
        CHECK(SQ_SUCCEEDED(sq_getstring(kinoko_primary_vm,-1,&last_error)) && std::strcmp(last_error,"preserved checkpoint error")==0);sq_pop(kinoko_primary_vm,1);}
    std::ofstream(tas/"command.txt")<<"2 takeover 0\n";
    auto controller=std::async(std::launch::async,[&] {
        bool requested_snapshot=false;
        for(int i=0;i<500;++i){std::ifstream in(tas/"state.txt");std::string line;std::getline(in,line);in.close();
            if(line.find("live-paused")!=line.npos && !requested_snapshot){std::ofstream(tas/"command.txt")<<"3 snapshot 0\n";requested_snapshot=true;}
            else if(requested_snapshot && line.find("KTAS1 3 2 ")==0 && line.find("live-paused")!=line.npos){
                std::ifstream snapshot(tas/"recording.krec",std::ios::binary);kinoko::replay::Reader exported(snapshot,std::string(64,'a'));
                if(exported.count()!=2){kinoko::tas::shutdown();return false;}
                std::ofstream(tas/"input.txt")<<"1 0\n";std::ofstream(tas/"command.txt")<<"4 target 3\n";return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));}
        kinoko::tas::shutdown();return false;
    });
    CHECK(kinoko_replay_begin_frame());CHECK(controller.get());kinoko::input::Frame action;
    kinoko_replay_input(&input_manager,action);CHECK(action.held[kinoko::input::Jump]==0 && action.released[kinoko::input::Jump]==1);
    CHECK(evaluate("score += rand();"));kinoko_replay_end_frame();kinoko_replay_finish();
    {std::ifstream in(tas/"branch.krec",std::ios::binary);kinoko::replay::Reader branch(in,std::string(64,'a'));CHECK(branch.count()==3);}
    // Rebuild argument list explicitly (option,value pairs).
    args={"contract","--save-dir",tas.u8string(),"--replay",(tas/"branch.krec").u8string(),"--replay-status",(tas/"verify.txt").u8string(),"--replay-identity",std::string(64,'a')};
    CHECK(parse(args));
    const int before=errors;CHECK(reset() && kinoko_replay_start());
    for(int i=0;i<3;++i){CHECK(kinoko_replay_begin_frame());kinoko::input::Frame a;kinoko_replay_input(&input_manager,a);
        camera.x+=float(a.held[kinoko::input::Jump]);CHECK(evaluate("score += rand();"));kinoko_replay_end_frame();}
    kinoko_replay_finish();CHECK(errors==before);
    // Execute actual edit plans through the real runtime, then verify the new
    // RNG/checkpoint stream from a fresh VM. Cover frame zero and a verified prefix.
    for(int first:{0,2}) {
        const auto edit=root/("edit-"+std::to_string(first));fs::create_directory(edit);
        {std::ofstream out(edit/"edit.bin",std::ios::binary);out.write("KTASED01",8);
        auto word=[&](uint32_t n){for(int b=0;b<4;++b)out.put(char(n>>(8*b)));};
        word(4);word(first);for(int f=0;f<4;++f)word(f==first?0:1u<<kinoko::input::Jump);}
        args={"contract","--save-dir",edit.u8string(),"--replay",(root/"record/session.krec").u8string(),
            "--replay-status",(edit/"generate.txt").u8string(),"--replay-identity",std::string(64,'a'),
            "--tas-dir",edit.u8string(),"--tas-output",(edit/"edited.krec").u8string()};
        CHECK(parse(args));
        CHECK(reset() && kinoko_replay_start());std::ofstream(edit/"command.txt")<<"1 seek 4\n";
        int held=0;const auto prior=errors;
        for(int f=0;f<4;++f){CHECK(kinoko_replay_begin_frame());kinoko::input::Frame a;
            kinoko_replay_input(&input_manager,a);held=f==first?0:held+1;
            CHECK(a.held[kinoko::input::Jump]==held);
            CHECK(a.released[kinoko::input::Jump]==(f==first&&first>0));
            camera.x+=float(held);CHECK(evaluate("score += rand();"));kinoko_replay_end_frame();}
        kinoko_replay_finish();CHECK(errors==prior);
        args={"contract","--save-dir",edit.u8string(),"--replay",(edit/"edited.krec").u8string(),
            "--replay-status",(edit/"verify.txt").u8string(),"--replay-identity",std::string(64,'a')};
        CHECK(parse(args));
        CHECK(reset() && kinoko_replay_start());
        for(int f=0;f<4;++f){CHECK(kinoko_replay_begin_frame());kinoko::input::Frame a;kinoko_replay_input(&input_manager,a);
            camera.x+=float(a.held[kinoko::input::Jump]);CHECK(evaluate("score += rand();"));kinoko_replay_end_frame();}
        kinoko_replay_finish();CHECK(errors==prior && status().find("COMPLETED 4 frames")!=std::string::npos);
    }
    for(int length:{3,6}) {
        const int first=length==3?1:4;
        const auto edited=root/("length-"+std::to_string(length));fs::create_directory(edited);
        {std::ofstream output(edited/"edit.bin",std::ios::binary);output.write("KTASED02",8);
        auto word=[&](uint32_t number){for(int byte=0;byte<4;++byte)output.put(char(number>>(8*byte)));};
        word(length);word(first);word(4);for(int frame=0;frame<length;++frame)word(frame==first?0:1u<<kinoko::input::Jump);}
        args={"contract","--save-dir",edited.u8string(),"--replay",(root/"record/session.krec").u8string(),
            "--replay-status",(edited/"generate.txt").u8string(),"--replay-identity",std::string(64,'a'),
            "--tas-dir",edited.u8string(),"--tas-output",(edited/"edited.krec").u8string()};
        CHECK(parse(args));
        CHECK(reset() && kinoko_replay_start());std::ofstream(edited/"command.txt")<<"1 speed 400\n";
        int duration=0;const int prior=errors;
        for(int frame=0;frame<length;++frame){
            if(frame==1)std::ofstream(edited/"command.txt")<<"2 seek "<<length<<'\n';
            CHECK(kinoko_replay_begin_frame());kinoko::input::Frame actions;kinoko_replay_input(&input_manager,actions);
            duration=frame==first?0:duration+1;CHECK(actions.held[kinoko::input::Jump]==duration);
            camera.x+=float(duration);CHECK(evaluate("score += rand();"));kinoko_replay_end_frame();
        }
        kinoko_replay_finish();CHECK(errors==prior);
        args={"contract","--save-dir",edited.u8string(),"--replay",(edited/"edited.krec").u8string(),
            "--replay-status",(edited/"verify.txt").u8string(),"--replay-identity",std::string(64,'a')};
        CHECK(parse(args));
        CHECK(reset() && kinoko_replay_start());
        for(int frame=0;frame<length;++frame){CHECK(kinoko_replay_begin_frame());kinoko::input::Frame actions;kinoko_replay_input(&input_manager,actions);
            camera.x+=float(actions.held[kinoko::input::Jump]);CHECK(evaluate("score += rand();"));kinoko_replay_end_frame();}
        kinoko_replay_finish();CHECK(errors==prior && status().find("COMPLETED "+std::to_string(length)+" frames")!=std::string::npos);
    }
    sq_close(kinoko_primary_vm);kinoko_primary_vm=nullptr;
    kinoko_priority_destroy(&actors.actors);
    SDL_UnsetEnvironmentVariable(env,"KINOKO_REPLAY_MODE");SDL_Quit();fs::current_path(original);
    std::printf("Record/playback, physical-input isolation and first divergent frame verified; fixtures retained at %s\n",root.string().c_str());
    return 0;
}
