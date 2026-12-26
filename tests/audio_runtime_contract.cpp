// Exercise the production implementation, including its private ownership
// boundaries. This target compiles it once, without the generated game host.
#include "../src/reconstructed/audio_runtime.cpp"
#include <cstdio>
#include <array>
#include <vector>
#include <type_traits>
#include "audio_output_fixture.hpp"
#include "allocation_failure.hpp"

namespace {
std::vector<unsigned char> fixture;
int fixture_reader[4]{};
std::size_t fixture_offset = 0;
int reader_destroys = 0;
int critical_section_identity{};
#define CHECK(value) do { if (!(value)) { \
    std::fprintf(stderr, "audio contract line %d: %s\n", __LINE__, #value); return 1; \
} } while (0)

using Buffer = AudioTestBuffer;
using kinoko::test::allocations_before_failure;
static_assert(!std::is_copy_constructible_v<BgmTrack>);
static_assert(std::is_nothrow_move_constructible_v<BgmTrack>);
static_assert(sizeof(BgmTrack::start_time) == 4);
}

extern "C" {
int32_t kinoko_active_bgm_slot = 0, kinoko_archive_count = 1;
char kinoko_packed_assets = 0;
const KinokoAudioHostSymbols* kinoko_audio_host_symbols(void) {
    static const KinokoAudioHostSymbols symbols{"test"};
    return &symbols;
}
int32_t kinoko_reader_open(KinokoArchiveReader **slot, const char*) {
    fixture_offset = 0;
    fixture_reader[1] = 1;
    fixture_reader[3] = static_cast<int32_t>(fixture.size());
    *slot = reinterpret_cast<KinokoArchiveReader*>(fixture_reader);
    return 1;
}
uint32_t kinoko_reader_size(KinokoArchiveReader*) { return static_cast<uint32_t>(fixture.size()); }
int32_t kinoko_reader_read_exact(KinokoArchiveReader*, void* output, uint32_t size) {
    if (fixture_offset + size > fixture.size()) return 0;
    std::memcpy(output, fixture.data() + fixture_offset, size);
    fixture_offset += size;
    return 1;
}
void kinoko_reader_close(KinokoArchiveReader*) { ++reader_destroys; }
uint32_t kinoko_safe_c_string_length(const char* text) { return text ? static_cast<uint32_t>(std::strlen(text)) : 0; }
void kinoko_trace(const char*) {}
void kinoko_trace_i32(const char*, int32_t) {}
void kinoko_trace_hresult(const char*, long) {}
void kinoko_trace_squirrel_name(const char*, int32_t) {}
}

int main() {
    QueueRecord queue{};
    CHECK(kinoko_audio_manager_list_init(queue));
    CHECK(queue.head->empty());
    std::uint32_t value = 77;
    CHECK(!kinoko_audio_list_pop(queue.head, &value) && value == 77);
    for (std::uint32_t n = 0; n < 128; ++n) kinoko_audio_list_push(queue.head, n);
    for (std::uint32_t n = 0; n < 128; ++n) {
        CHECK(kinoko_audio_list_pop(queue.head, &value));
        CHECK(value == n);
    }
    CHECK(queue.head->empty());
    kinoko_audio_clear_queue(queue.head);
    CHECK(queue.head == nullptr);

    kinoko_audio_manager_construct();
    CHECK(g_kinoko_audio_manager_initialized);
    auto& manager = g_kinoko_audio_manager_state;
    CHECK(manager.master_gain == 1 && manager.stream_gain == 1);
    std::uint32_t first = 0, second = 0;
    CHECK(kinoko_audio_handle_create(&manager.handles, &first));
    CHECK(kinoko_audio_handle_create(&manager.handles, &second));
    CHECK(first == 0x10000 && second == 0x20001);
    auto* record = kinoko_audio_handle_lookup(&manager.handles, first);
    CHECK(record && record->gain == 1 && record->playback_state == 3 && !record->ready);
    CHECK(record->path.value->empty());
    CHECK(!kinoko_audio_handle_lookup(&manager.handles, first + 0x10000));
    CHECK(!kinoko_audio_handle_lookup(&manager.handles, 0xffff));
    const char path[] = "long-path-owned-by-buffer.cv3";
    record->path.value->assign(path, sizeof(path) - 1);
    CHECK(std::strcmp(kinoko_audio_buffer_path(record), path) == 0);

    Buffer source;
    {
        BgmTrack track;
        track.buffer = source.borrow();
        track.handle = 29;
        track.channels = 1;
        track.volume = 1;
        track.buffer_bytes = 16;
        track.write_offset = 12;
        const unsigned char samples[]{1, 2, 3, 4, 5, 6, 7, 8};
        CHECK(kinoko_bgm_write_buffer(&track, samples, sizeof(samples)));
        CHECK(source.locks == 1 && source.unlocks == 1);
        CHECK(std::memcmp(source.bytes.data() + 12, samples, 4) == 0);
        CHECK(std::memcmp(source.bytes.data(), samples + 4, 4) == 0);
        CHECK(track.write_offset == 4);
        source.fail_lock = true;
        CHECK(!kinoko_bgm_write_buffer(&track, samples, sizeof(samples)));
        CHECK(source.unlocks == 1 && track.write_offset == 4);
        source.fail_lock = false;
        auto moved = std::move(track);
        CHECK(!track.buffer && moved.buffer.get() == &source && source.releases == 0);
        kinoko_bgm_release_state(&moved);
        CHECK(source.releases == 1 && source.stops == 1 && !moved.buffer);
        kinoko_bgm_release_state(&moved);
        CHECK(source.releases == 1);
    }
    Buffer sound;
    g_kinoko_se_entry_count = 1;
    g_kinoko_se_entries[0].id = 123;
    g_kinoko_se_entries[0].buffer = sound.borrow();
    sound.status = 1u;
    CHECK(kinoko_audio_play_sound(123) == 1);
    CHECK(sound.stops == 1 && sound.plays == 1 && sound.cursor == 0);
    kinoko_se_entries_release();
    CHECK(sound.releases == 1 && g_kinoko_se_entry_count == 0);
    kinoko_se_entries_release();
    CHECK(sound.releases == 1);

    // CV3 is the original packed 18-byte WaveHeader + 4-byte payload length.
    WaveHeader format{};
    format.wFormatTag = pcm_format_tag; format.nChannels = 1;
    format.nSamplesPerSec = 22050; format.nAvgBytesPerSec = 44100;
    format.nBlockAlign = 2; format.wBitsPerSample = 16;
    fixture.resize(26);
    std::memcpy(fixture.data(), &format, sizeof(format));
    const unsigned char pcm[]{0x11, 0x22, 0x33, 0x44};
    const std::uint32_t payload = sizeof(pcm);
    std::memcpy(fixture.data() + 18, &payload, 4);
    std::memcpy(fixture.data() + 22, pcm, 4);
    unsigned char* decoded = nullptr;
    uint32_t decoded_size = 0;
    WaveHeader parsed{};
    CHECK(kinoko_se_parse_wave_asset("fixture.cv3", &parsed, &decoded, &decoded_size));
    CHECK(decoded_size == 4 && parsed.nSamplesPerSec == 22050);
    CHECK(std::memcmp(decoded, pcm, 4) == 0);
    std::free(decoded);
    fixture.resize(24);
    decoded = nullptr;
    CHECK(!kinoko_se_parse_wave_asset("fixture.cv3", &parsed, &decoded, &decoded_size));
    CHECK(decoded == nullptr && reader_destroys == 2);

    // 40A9A0 volume fades retain a silent track; 40A950 marks it for retirement.
    Buffer fade_buffer;
    {
        BgmTrack track;
        track.buffer = fade_buffer.borrow();
        track.volume = 1;
        kinoko_bgm_begin_fade_locked(&track, 100, 0.0f, 0, false);
        track.fade_started = 10;
        update_track_fade(track, 110);
        CHECK(track.buffer && track.volume == 0 && !track.retirement_requested);
        CHECK(fade_buffer.releases == 0);
        kinoko_bgm_begin_fade_locked(&track, 100, 0.0f, 0, true);
        track.fade_started = 10;
        update_track_fade(track, 110);
        CHECK(track.retirement_requested && fade_buffer.releases == 0);
        kinoko_bgm_release_state(&track);
    }
    CHECK(fade_buffer.releases == 1);

    // Fades cross tick rollover and retain delayed starts on either side of it.
    for (const uint32_t fade_start : {0xfffffff0u, 16u}) {
        for (const bool retire : {false, true}) {
            Buffer buffer;
            BgmTrack track;
            track.buffer = buffer.borrow();
            track.volume = 1;
            kinoko_bgm_begin_fade_locked(&track, 64, 0.0f, 0, retire);
            track.fade_started = fade_start;
            update_track_fade(track, 0xfffffff0u);
            CHECK(track.volume == 1 && track.fade_duration == 64);
            update_track_fade(track, fade_start);
            CHECK(track.volume == 1 && !track.retirement_requested);
            update_track_fade(track, fade_start + 32u);
            CHECK(track.volume == 0.5f && track.fade_duration == 64);
            update_track_fade(track, fade_start + 64u);
            CHECK(track.volume == 0 && track.fade_duration == 0);
            CHECK(track.retirement_requested == retire && buffer.releases == 0);
            kinoko_bgm_release_state(&track);
            CHECK(buffer.releases == 1);
        }
    }

    // A running maximum-duration fade may skip the exact completion tick.
    {
        Buffer buffer;
        BgmTrack track;
        track.buffer = buffer.borrow();
        track.volume = 1;
        kinoko_bgm_begin_fade_locked(&track, INT32_MAX, 0.0f, 0, true);
        track.fade_started = 0xfffffff0u;
        update_track_fade(track, track.fade_started + 1u);
        update_track_fade(track, track.fade_started + 0x7ffffffeu);
        CHECK(track.fade_duration == INT32_MAX && !track.retirement_requested);
        update_track_fade(track, track.fade_started + 0x80000000u);
        CHECK(track.fade_duration == 0 && track.volume == 0);
        CHECK(track.retirement_requested && buffer.releases == 0);
        kinoko_bgm_release_state(&track);
        CHECK(buffer.releases == 1);
    }

    // Scheduling preserves the strict-after deadline, including deadline zero.
    struct StartCase {
        uint32_t now;
        int32_t delay;
        uint32_t fade_start;
        uint32_t expected_fade_start;
    };
    const StartCase starts[]{
        {100u, 32, 100u, 133u},
        {0xfffffff0u, 32, 0xfffffff0u, 17u},
        {0xfffffff0u, 16, 0xfffffff0u, 1u},
        {1u, INT32_MAX, 1u, 0x80000001u},
        {0xfffffff0u, 32, 48u, 48u},
    };
    auto* start_request = kinoko_audio_handle_lookup(&manager.handles, second);
    CHECK(start_request);
    start_request->ready = 1;
    for (const auto& start : starts) {
        Buffer buffer;
        auto& track = g_kinoko_bgm_track;
        track.buffer = buffer.borrow();
        track.handle = second;
        track.volume = 1;
        kinoko_bgm_begin_fade_locked(&track, 64, 0.0f, 0, false);
        track.fade_started = start.fade_start;
        CHECK(schedule_playback_start_at(&manager, second, start.delay, start.now));
        const uint32_t deadline = start.now + static_cast<uint32_t>(start.delay);
        CHECK(start_request->start_time == deadline && track.start_pending);
        start_due_track(track, start.now);
        update_track_fade(track, start.now);
        CHECK(!track.started && buffer.plays == 0 && track.volume == 1);
        start_due_track(track, deadline);
        update_track_fade(track, deadline);
        CHECK(!track.started && buffer.plays == 0 && track.volume == 1);
        start_due_track(track, deadline + 1u);
        CHECK(track.started && track.playing && buffer.plays == 1);
        CHECK(!track.start_pending && track.start_time == 0);
        CHECK(track.fade_started == start.expected_fade_start);
        start_due_track(track, deadline + 2u);
        CHECK(buffer.plays == 1);
        update_track_fade(track, deadline + 1u);
        CHECK(track.volume == 1);
        update_track_fade(track, start.expected_fade_start + 32u);
        CHECK(track.volume == 0.5f);
        kinoko_bgm_release_state(&track);
        CHECK(buffer.releases == 1);
    }
    {
        Buffer buffer;
        auto& track = g_kinoko_bgm_track;
        track.buffer = buffer.borrow();
        track.handle = second;
        CHECK(schedule_playback_start_at(&manager, second, 16, 0xfffffff0u));
        CHECK(track.start_pending && track.start_time == 0 && buffer.plays == 0);
        CHECK(schedule_playback_start_at(&manager, second, 0, 0xfffffffeu));
        CHECK(track.started && !track.start_pending && buffer.plays == 1);
        kinoko_bgm_release_state(&track);
        CHECK(buffer.releases == 1);
    }

    // Retired playback leaves the active queue before the loader frees its owner.
    Buffer retired_buffer;
    g_kinoko_bgm_track.buffer = retired_buffer.borrow();
    g_kinoko_bgm_track.handle = first;
    g_kinoko_bgm_track.retirement_requested = true;
    kinoko_active_bgm_slot = first;
    manager.active.head->push_back(first);

    // A failed archive must preserve the old track and the new request
    // available to the loader for cleanup. No real decoder or device is used.
    uint32_t queued = 0;
    CHECK(kinoko_audio_handle_create(&manager.handles, &queued));
    CHECK(prepare_playback_request(manager, queued, "queued", 0, true, 1.0f));
    allocations_before_failure = 0;
    kinoko_bgm_process_pending_locked();
    CHECK(allocations_before_failure == -1 && manager.pending.head->empty());
    CHECK(manager.retired.head->size() == 1 && manager.retired.head->front() == queued);
    CHECK(g_kinoko_bgm_track.buffer.get() == &retired_buffer && fading_tracks.empty());
    release_retired_requests_locked();
    CHECK(!kinoko_audio_handle_lookup(&manager.handles, queued) && kinoko_active_bgm_slot == first);

    // Neither moving an active request nor repeating its retirement allocates.
    allocations_before_failure = 0;
    kinoko_bgm_service_all_locked();
    retire_playback_request(first);
    CHECK(allocations_before_failure == 0);
    allocations_before_failure = -1;
    CHECK(manager.active.head->empty() && manager.retired.head->size() == 1);
    CHECK(kinoko_audio_handle_lookup(&manager.handles, first) && retired_buffer.releases == 0);
    release_retired_requests_locked();
    CHECK(!kinoko_audio_handle_lookup(&manager.handles, first));
    CHECK(manager.retired.head->empty() && retired_buffer.releases == 1 && !kinoko_active_bgm_slot);

    // Failure before publication leaves no unqueued handle for a worker to find.
    const std::string long_name(700, 'a');
    for (const char* name : {"short", long_name.c_str()}) {
        uint32_t failed = 0;
        CHECK(kinoko_audio_handle_create(&manager.handles, &failed));
        kinoko_active_bgm_slot = static_cast<int32_t>(failed);
        allocations_before_failure = 0;
        CHECK(!prepare_playback_request(manager, failed, name, 0, false, 1.0f));
        CHECK(allocations_before_failure == -1 && !kinoko_active_bgm_slot);
        CHECK(!kinoko_audio_handle_lookup(&manager.handles, failed));
        CHECK(manager.handles.live_count == 1 && manager.handles.live_handles->front() == second);
        CHECK(manager.active.head->empty() && manager.pending.head->empty() && manager.retired.head->empty());
    }

    // A synchronous failure must not consume an older pending request. A
    // cancellation then transfers that pending request exactly once.
    CHECK(prepare_playback_request(manager, second, "pending", 0, true, 1.0f));
    uint32_t immediate = 0;
    CHECK(kinoko_audio_handle_create(&manager.handles, &immediate));
    CHECK(!prepare_playback_request(manager, immediate, "sync", 0, false, 1.0f));
    CHECK(manager.pending.head->size() == 1 && manager.pending.head->front() == second);
    CHECK(manager.retired.head->size() == 1 && manager.retired.head->front() == immediate);
    retire_playback_request(second);
    CHECK(manager.pending.head->empty() && manager.retired.head->back() == second);
    release_retired_requests_locked();
    CHECK(manager.handles.live_handles->empty() && !manager.handles.live_count);

    // More than 32 overlapping BGM streams must not evict an unrelated owner.
    std::array<Buffer, 34> overlapping;
    for (auto& buffer : overlapping) {
        g_kinoko_bgm_track.buffer = buffer.borrow();
        kinoko_bgm_archive_current_track();
    }
    CHECK(fading_tracks.size() == overlapping.size());
    for (auto& buffer : overlapping) CHECK(buffer.releases == 0);
    kinoko_bgm_release_all_tracks_locked();
    for (auto& buffer : overlapping) CHECK(buffer.releases == 1);

    // Real Windows event/thread contracts, compiled but not run in this batch.
    CHECK(kinoko_audio_start_workers() != 0);
    CHECK(audio_workers.initialized);
    CHECK(kinoko_audio_shutdown_resources() == 1);
    CHECK(!audio_workers.initialized && !audio_workers.update_thread);
    CHECK(!audio_workers.loader_thread && !audio_workers.queue_event && !audio_workers.stop_event);
    CHECK(!g_kinoko_audio_manager_initialized);
    kinoko_audio_manager_construct();
    CHECK(g_kinoko_audio_manager_initialized);
    CHECK(kinoko_audio_shutdown_resources() == 1);
    std::puts("PASS: audio layouts, handles, FIFO, buffer ownership, portable output calls, CV3 and worker teardown");
}
