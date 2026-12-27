#include "kinoko/tas_bridge.hpp"
#include "kinoko/exclusive_output.hpp"
#include "kinoko/tas_edit_plan.hpp"
#include "kinoko/replay.hpp"
#include "kinoko/runtime_options.hpp"
#include "kinoko/audio_output.hpp"
#include "tas_window_shortcuts.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <sstream>
#include <limits>
#include <vector>
#include <array>
namespace kinoko::tas {
namespace {
std::atomic<bool> stopping{false};
std::atomic<uint64_t> count{0};
std::atomic<uint32_t> window_mask{0};
enum class WindowCommand { none, step, toggle };
std::atomic<WindowCommand> window_command{WindowCommand::none};
WindowShortcuts previous_keys{};
std::atomic<bool> focus_requested{false};
uint64_t shortcut_sequence=0;
std::atomic<uint32_t> speed_percent{100};
std::atomic<bool> fast_seek{false};
std::atomic<uint64_t> fast_target{0},preview_request{0},preview_completed{0};
std::atomic<uint64_t> preview_failed{UINT64_MAX};
uint64_t next_frame_ns=0;
uint64_t next_fast_command_poll=0;
uint64_t last_command_frame=0;
bool profile_enabled=false;
uint64_t profile_start=0,profile_first=0;
std::array<std::atomic<uint64_t>,size_t(ProfileStage::count)> profile_times{},profile_calls{};
std::array<std::atomic<uint64_t>,size_t(ProfilePacket::count)> profile_packets{};
void begin_profile(uint64_t frames) {
    if(!profile_enabled)return;
    for(auto& value:profile_times)value=0;
    for(auto& value:profile_calls)value=0;
    for(auto& value:profile_packets)value=0;
    profile_first=frames;profile_start=SDL_GetTicksNS();
}
void end_profile(uint64_t frames) {
    if(!profile_enabled || !profile_start)return;
    const auto elapsed=SDL_GetTicksNS()-profile_start;
    std::ofstream out(runtime::options().tas_dir/"seek-profile.txt",std::ios::app);
    out<<"first="<<profile_first<<" completed="<<frames<<" wall_ms="<<double(elapsed)/1000000
       <<" fps="<<double(frames-profile_first)*1000000000/double(elapsed)<<'\n';
    const char* names[]={"update","draw","render_wait","render_poll","boundary_io"};
    for(size_t i=0;i<profile_times.size();++i)out<<names[i]<<"_ms="<<double(profile_times[i].load())/1000000<<" calls="<<profile_calls[i].load()<<'\n';
    const char* packets[]={"deferred","mixed","offscreen","submitted"};
    for(size_t i=0;i<profile_packets.size();++i)out<<packets[i]<<"_packets="<<profile_packets[i].load()<<'\n';
    out<<"---\n";profile_start=0;
}
uint64_t sequence=0,target=1;
struct PublishedState {
    uint64_t sequence = UINT64_MAX;
    uint64_t frames = 0, total = 0, time_ns = 0;
    std::string_view phase;
};
PublishedState published;
bool takeover=false,free_run=false;
bool snapshot_requested=false;
bool pause_pending=false;
uint64_t last_input=0;uint32_t mask=0;
EditPlan edits;
void (*flush_handler)()=nullptr;
const auto& directory(){return runtime::options().tas_dir;}
bool close_and_replace(io::ExclusiveOutput& out, const std::filesystem::path& temporary,
                       const std::filesystem::path& destination) {
    // A stale or concurrently owned temporary must be left untouched.
    if (!out.is_open()) return false;
    // A buffered write can first report failure on close. Keep the last complete file.
    out.close();
    std::error_code ec;
    for (unsigned attempt = 0; out; ++attempt) {
        std::filesystem::rename(temporary, destination, ec);
        if (!ec) return true;
        // A Windows reader can briefly block replacement. Retry the rename
        // without rewriting the frame or flushing the recording again.
        if (attempt >= 15 || (ec != std::errc::permission_denied &&
                              ec != std::errc::device_or_resource_busy)) break;
        SDL_Delay(2);
    }
    // Release our scratch name for a later progress or preview update.
    std::filesystem::remove(temporary, ec);
    return false;
}
bool publish(uint64_t frames, uint64_t total, std::string_view phase) {
    const bool acknowledged = sequence == published.sequence;
    if (acknowledged && frames == published.frames && total == published.total && phase == published.phase)
        return true;
    if (flush_handler && (phase == "paused" || phase == "live-paused")) flush_handler();
    const auto now = SDL_GetTicksNS();
    // Progress is UI telemetry; command acknowledgements and pauses are exact.
    const bool progress = acknowledged && (phase == "playing" || phase == "live");
    if (progress && now - published.time_ns < 16000000) return true;
    const auto path = directory() / "state.tmp";
    io::ExclusiveOutput out(path);
    out << "KTAS1 " << sequence << ' ' << frames << ' ' << total << ' ' << phase << '\n';
    if (!close_and_replace(out, path, directory() / "state.txt")) return progress;
    published = {sequence, frames, total, now, phase};
    return true;
}
}
bool enabled(){return !directory().empty();}
bool embedded(){return enabled() && !runtime::options().tas_window;}
void pump_window(SDL_Window* window) {
    if(!enabled() || embedded())return;
    const bool raise = focus_requested.load();
    if (raise) SDL_RaiseWindow(window);
    const bool focused=(SDL_GetWindowFlags(window)&SDL_WINDOW_INPUT_FOCUS)!=0;
    const bool* keys=SDL_GetKeyboardState(nullptr);uint32_t value=0;
    auto set=[&](SDL_Scancode key,uint32_t bits){if(focused && keys[key])value|=bits;};
    set(SDL_SCANCODE_LEFT,(1u<<0)|(1u<<15));set(SDL_SCANCODE_RIGHT,(1u<<1)|(1u<<16));
    set(SDL_SCANCODE_UP,(1u<<2)|(1u<<8)|(1u<<9)|(1u<<17));set(SDL_SCANCODE_DOWN,(1u<<3)|(1u<<10)|(1u<<18));
    set(SDL_SCANCODE_Z,(1u<<4)|(1u<<11));set(SDL_SCANCODE_X,(1u<<5)|(1u<<6)|(1u<<7));
    set(SDL_SCANCODE_A,(1u<<12)|(1u<<13));set(SDL_SCANCODE_C,1u<<14);
    set(SDL_SCANCODE_SPACE,1u<<4);set(SDL_SCANCODE_RETURN,1u<<11);set(SDL_SCANCODE_ESCAPE,1u<<13);
    window_mask=value;
    update_window_shortcuts({focused && keys[SDL_SCANCODE_F10], focused && keys[SDL_SCANCODE_F9],
                             focused && keys[SDL_SCANCODE_F8]});
    // Release the waiting boundary only after the SDL request and this input sample.
    if (raise) focus_requested = false;
}
void update_window_shortcuts(WindowShortcuts pressed) {
    if (pressed.step && !previous_keys.step) window_command = WindowCommand::step;
    else if (pressed.toggle && !previous_keys.toggle) window_command = WindowCommand::toggle;
    if (pressed.record && !previous_keys.record) {
        // The editor owns takeover/recovery; queue an intent, never mutate
        // recording mode locally. Unique files retain clicks while it is busy.
        const auto id=++shortcut_sequence;
        const auto temporary = directory() / "shortcut.tmp";
        io::ExclusiveOutput out(temporary);
        out << "KTASKEY1 " << id << " toggle-recording\n";
        close_and_replace(out, temporary, directory() / ("shortcut-" + std::to_string(id) + ".txt"));
    }
    previous_keys = pressed;
}
void start(){
    if(!enabled())return;
    next_fast_command_poll=0;
    last_command_frame=0;
    const auto* profile=SDL_getenv("KINOKO_TAS_PROFILE");profile_enabled=profile && std::string(profile)=="1";profile_start=0;
    stopping=false;count=0;sequence=0;target=1;takeover=false;free_run=false;mask=0;last_input=0;edits={};speed_percent=100;next_frame_ns=0;
    fast_seek=false;fast_target=0;preview_request=0;preview_completed=0;audio::mute_output(false);
    published = {};
    preview_failed = UINT64_MAX;
    snapshot_requested=false;
    pause_pending=false;
    focus_requested=false;
    window_mask = 0;
    window_command = WindowCommand::none;
    previous_keys = {};
    const auto plan=directory()/"edit.bin";
    if(std::filesystem::exists(plan)){std::ifstream in(plan,std::ios::binary);edits.read(in);}
    const auto temporary = directory() / "capabilities.tmp";
    io::ExclusiveOutput capabilities(temporary);
    capabilities << "KTAS1 edits-v1 edits-v2 pacing-v1 pacing-075-v1 seek-fast-v1 snapshot-v1 focus-v1 shortcuts-v1\n";
    if (!close_and_replace(capabilities, temporary, directory() / "capabilities.txt"))
        throw std::runtime_error("Cannot publish TAS capabilities");
}
bool fast_seeking(){return fast_seek.load();}
bool publish_preview(uint64_t frames){return !fast_seeking() || frames>=fast_target.load();}
uint64_t requested_preview(){return preview_request.load();}
void rendered(uint64_t frames){preview_completed=frames;}
void set_flush_handler(void (*handler)()){flush_handler=handler;}
bool profiling(){return profile_enabled && fast_seeking();}
void profile_time(ProfileStage stage,uint64_t nanoseconds){profile_times[size_t(stage)].fetch_add(nanoseconds,std::memory_order_relaxed);profile_calls[size_t(stage)].fetch_add(1,std::memory_order_relaxed);}
void profile_packet(ProfilePacket kind){profile_packets[size_t(kind)].fetch_add(1,std::memory_order_relaxed);}
uint64_t frame_interval_ns(){return 100000000000ull/(60*speed_percent.load());}
void pace_frame() {
    if(fast_seeking()){next_frame_ns=0;return;}
    const uint64_t now=SDL_GetTicksNS(),interval=frame_interval_ns();
    if(!next_frame_ns || now>next_frame_ns+interval)next_frame_ns=now+interval;
    else next_frame_ns+=interval;
    if(next_frame_ns>now)SDL_DelayNS(next_frame_ns-now);
}
void shutdown(){stopping=true;fast_seek=false;audio::mute_output(false);}
bool boundary(uint64_t frames,uint64_t total,bool live) {
    if(!enabled())return true;
    if(!live && !edits.masks.empty() && total!=edits.source_count)throw std::runtime_error("TAS edit plan/source length mismatch");
    while(!stopping.load()) {
        const auto profile_tick=profiling()?SDL_GetTicksNS():0;
        const auto local = window_command.exchange(WindowCommand::none);
        if (!pause_pending && !fast_seeking() && edits.masks.empty()) {
            if (local == WindowCommand::step) { free_run = false; target = frames + 1; }
            if (local == WindowCommand::toggle) { free_run = !free_run; target = frames; }
        }
        uint64_t seq=0,arg=0;std::string verb;bool read=false;
        // Fast simulation can execute thousands of frames per second. Poll the
        // control file at most every 2 ms while advancing, always at the target.
        const auto command_now=SDL_GetTicksNS();
        if(!fast_seeking() || frames>=target || frames<=last_command_frame || command_now>=next_fast_command_poll){
            std::ifstream in(directory()/"command.txt");read=bool(in>>seq>>verb>>arg);
            next_fast_command_poll=command_now+2000000;
        }
        last_command_frame=frames;
        if(read && seq>sequence) {
            sequence=seq;
            if(verb=="stop"){shutdown();return false;}
            // Snapshot and takeover leave boundary() before the paused frame
            // is acknowledged. Ignore competing F9/F10 until publication,
            // including keys received while a regular pause is flushing.
            pause_pending = verb == "pause" || verb == "snapshot" || verb == "takeover";
            if(verb=="run" || verb=="target" || verb=="takeover") {
                fast_seek=false;preview_request=0;next_frame_ns=0;audio::mute_output(false);
            }
            if(verb=="pause"){free_run=false;target=frames;}
            if(verb=="snapshot"){free_run=false;target=frames;snapshot_requested=true;return true;}
            if(verb=="focus" && !embedded())focus_requested=true;
            if(verb=="target"){free_run=false;target=arg;}
            if (verb == "seek") {
                const auto limit = edits.masks.empty() ? total : edits.masks.size();
                if (!arg || ((!live || !edits.masks.empty()) && arg > limit))
                    throw std::runtime_error("TAS seek target outside recording");
                free_run = false;
                target = std::min(arg, replay::maximum_frames);
                fast_target = target;
                fast_seek = frames < target;
                next_frame_ns=0;audio::mute_output(fast_seeking());
                if(fast_seeking())begin_profile(frames);
            }
            if(verb=="run")free_run=true;
            if(verb=="speed") {
                if(arg!=25 && arg!=50 && arg!=75 && arg!=100 && arg!=200 && arg!=400)throw std::runtime_error("Unsupported TAS speed");
                speed_percent=uint32_t(arg);next_frame_ns=0;
            }
            if (verb == "takeover") {
                takeover = frames < replay::maximum_frames;
                free_run = false;
                target = frames;
                mask = 0;
                // Only the live boundary can acknowledge this command. Publishing
                // "paused" here would expose the new sequence in the old mode.
                if (takeover) return true;
            }
        }
        if (!edits.masks.empty()) total = edits.masks.size();
        // Pause before the writer rejects another frame. Leave the last
        // complete prefix available to snapshot and stop commands.
        const bool at_end = frames >= total && (!edits.masks.empty() || (!live && !takeover));
        if (frames >= replay::maximum_frames || at_end) {
            free_run = false;
            target = frames;
        }
        const bool advance=free_run || frames<target;
        if(profile_tick)profile_time(ProfileStage::boundary_io,SDL_GetTicksNS()-profile_tick);
        if(focus_requested.load()){SDL_Delay(1);continue;}
        if (!advance && preview_failed.load() == frames && preview_completed.load() != frames)
            throw std::runtime_error("Cannot publish TAS preview");
        if(!advance && fast_seeking()) {
            // Cancellation must expose the actual last simulated frame, too.
            if(preview_completed.load()!=frames) {
                preview_request=frames;SDL_Delay(1);continue;
            }
            fast_seek=false;preview_request=0;next_frame_ns=0;audio::mute_output(false);
            end_profile(frames);
        }
        if (!publish(frames, total, advance ? (live ? "live" : "playing") : (live ? "live-paused" : "paused")))
            throw std::runtime_error("Cannot publish TAS state");
        if(advance && !live && !edits.masks.empty() && frames==edits.first)takeover=true;
        if (pause_pending) {
            window_command = WindowCommand::none; // Include keys sampled during the flush.
            pause_pending = false;
        }
        if(advance)return true;
        SDL_Delay(2);
    }
    return false;
}
bool take_control(){const bool value=takeover;takeover=false;return value;}
bool take_snapshot_request(){const bool value=snapshot_requested;snapshot_requested=false;return value;}
uint32_t input_mask() {
    if(!edits.masks.empty()){const auto frame=count.load();if(frame>=edits.masks.size())throw std::runtime_error("TAS edit plan exhausted");return edits.masks[size_t(frame)];}
    std::ifstream in(directory()/"input.txt");uint64_t stamp;uint32_t value;
    if(in>>stamp>>value) {if(stamp!=last_input){last_input=stamp;mask=value;}}
    // The editor sends a zero mask on focus loss and refreshes its input lease every tick.
    std::error_code ec;const auto time=std::filesystem::last_write_time(directory()/"input.txt",ec);
    if(ec || std::filesystem::file_time_type::clock::now()-time>std::chrono::seconds(1))mask=0;
    return (mask | window_mask.load()) & ((1u << input::Count) - 1);
}
void completed(uint64_t frames){count=frames;}
uint64_t frame_number(){return count.load();}
void failure(const std::string& message) {
    shutdown();
    if (!enabled()) return;
    const auto temporary = directory() / "error.tmp";
    io::ExclusiveOutput out(temporary);
    out << message;
    // Either file can be the reason we are here. Try both independently.
    close_and_replace(out, temporary, directory() / "error.txt");
    publish(count, 0, "failed");
}
void finish() {
    shutdown();
    if (enabled() && !publish(count, 0, "finished"))
        throw std::runtime_error("Cannot publish final TAS state");
}
void image(uint64_t frames,uint32_t width,uint32_t height,const void* rgba) {
    if (!enabled() || !rgba || !width || !height || width > 4096 || height > 4096) return;
    const auto path = directory() / "image.tmp";
    io::ExclusiveOutput out(path, std::ios::binary);
    out.write("KTASIMG1", 8);
    auto number = [&](uint64_t n, int size) {
        for (int i = 0; i < size; ++i) out.put(char(n >> (8 * i)));
    };
    number(frames, 8);
    number(width, 4);
    number(height, 4);
    out.write(static_cast<const char*>(rgba), size_t(width) * height * 4);
    if (close_and_replace(out, path, directory() / "image.rgba")) preview_completed = frames;
    else preview_failed = frames;
}
}
