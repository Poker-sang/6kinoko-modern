#include "kinoko/audio_runtime.h"
#include "kinoko/audio_host.h"
#include "kinoko/audio_records.hpp"
#include "kinoko/audio_math.h"
#include "kinoko/audio_output.hpp"
#include "kinoko/memory_access.hpp"
#include "kinoko/script_diagnostics.hpp"
#include "kinoko/runtime_sync.hpp"
#include "kinoko/runtime_clock.h"
#include <atomic>
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <cstdint>
#include <memory>
#include <new>
#include <utility>

// The original codec uses memory callbacks, not host FILE* or new search paths.
#include "kinoko/vorbis_decoder.hpp"

using float32_t = float;
using float80_t = long double;
using namespace kinoko::audio;
using CriticalLock = kinoko::runtime::Lock;
using namespace kinoko::runtime;

static int32_t run_audio_update_worker();
static int32_t run_audio_loader_worker();
static int32_t service_audio_tick();

namespace {
constexpr size_t asset_path_capacity=260; // Original asset-name buffer limit.
constexpr uint16_t pcm_format_tag=1;
#pragma pack(push,1)
struct WaveHeader {
    uint16_t wFormatTag, nChannels;
    uint32_t nSamplesPerSec, nAvgBytesPerSec;
    uint16_t nBlockAlign, wBitsPerSample, cbSize;
};
#pragma pack(pop)
static_assert(offsetof(WaveHeader,nSamplesPerSec)==4 && offsetof(WaveHeader,cbSize)==16);
constexpr uint32_t RETDEC_BGM_BUFFER_BYTES = 0x100000u;
constexpr uint32_t RETDEC_BGM_CHUNK_BYTES = 0x8000u;
constexpr int RETDEC_BGM_MAX_CHANNELS = 8;
constexpr uint32_t RETDEC_BGM_GUARD_BYTES = 16u;
constexpr int RETDEC_SE_MAX_ENTRIES = 128;
static_assert(sizeof(WaveHeader) == 18); // CV3 on-disk header, not a native output object.

// The track exclusively owns its secondary buffer, decoder and decoder input.
// Moving transfers those owners; copying is impossible. Native ABI buffer
// records only describe requests and never own these resources.
struct BgmTrack {
    BgmTrack() = default;
    BgmTrack(const BgmTrack&) = delete;
    BgmTrack& operator=(const BgmTrack&) = delete;
    BgmTrack(BgmTrack&&) noexcept = default;
    BgmTrack& operator=(BgmTrack&& other) noexcept {
        if (this != &other) {
            // Close the decoder before releasing its borrowed input memory.
            this->~BgmTrack();
            new (this) BgmTrack(std::move(other));
        }
        return *this;
    }
    kinoko::memory::Allocation<unsigned char> encoded_data;
    kinoko::memory::Allocation<short> decoded_samples;
    kinoko::memory::Allocation<short> decode_scratch;
    std::unique_ptr<VorbisDecoder> decoder;
    OutputBufferPtr buffer;
    uint32_t buffer_bytes = 0;
    uint32_t encoded_bytes = 0;
    uint32_t decoded_bytes = 0;
    uint32_t sample_rate = 0;
    uint16_t channels = 0;
    std::uint32_t handle = 0;
    uint32_t loop_start_frame = 0;
    uint32_t loop_end_frame = 0;
    uint32_t source_frame = 0;
    uint32_t write_offset = 0;
    uint32_t write_window_start = 0;
    uint32_t play_offset = 0;
    uint32_t buffered_bytes = 0;
    uint32_t start_time = 0;
    bool start_pending = false; // A wrapped deadline of zero is still scheduled.
    int source_ended = 0;
    int looping = 0;
    int started = 0;
    float volume = 0;
    float fade_from = 0;
    float fade_to = 0;
    uint32_t fade_started = 0;
    uint32_t fade_duration = 0;
    bool fade_waiting = false;
    int playing = 0;
    bool retire_after_fade = false;
    bool retirement_requested = false;
};
struct SoundSlot {
    OutputBufferPtr buffer;
    uint32_t buffer_bytes = 0;
    int in_use = 0;
};
struct SoundEntry {
    int id = 0;
    OutputBufferPtr buffer;
    uint32_t buffer_bytes = 0;
};
struct SoundPool {
    SoundSlot stream_slots[32];
    float master_volume = 0;
    int initialized = 0;
};
// Shared backend lifetime extends through every outstanding stream.
std::shared_ptr<OutputDevice> g_audio_device;
ManagerRecord g_kinoko_audio_manager_state{};
int g_kinoko_audio_manager_initialized = 0;
SoundPool g_kinoko_se_pool;
SoundEntry g_kinoko_se_entries[RETDEC_SE_MAX_ENTRIES];
int g_kinoko_se_entry_count = 0;
BgmTrack g_kinoko_bgm_track;
std::list<BgmTrack> fading_tracks;
inline int32_t& active_bgm_slot = kinoko_active_bgm_slot;
inline char& packed_assets_slot = kinoko_packed_assets;
// Own both workers, their wake events and the lock protecting playback state.
// Events and the lock outlive the joined workers, including partial startup.
struct AudioWorkers {
    EventOwner queue_event, stop_event;
    Thread update_thread, loader_thread;
    std::atomic<bool> running{false};
    bool initialized = false;
    std::recursive_mutex lock;
    AudioWorkers() = default;
    bool is_running() { return running.load(); }
    void notify_loader() { if (queue_event) kinoko::runtime::signal(queue_event.get()); }
    void stop_and_join() {
        running.store(false);
        if (stop_event) kinoko::runtime::signal(stop_event.get());
        notify_loader();
        for (auto* thread : {&update_thread, &loader_thread}) {
            if (*thread) {
                
                thread->reset();
            }
        }
        queue_event.reset();
        stop_event.reset();
        initialized = false;
    }
    ~AudioWorkers() { stop_and_join(); }
    AudioWorkers(const AudioWorkers&) = delete;
    AudioWorkers& operator=(const AudioWorkers&) = delete;
} audio_workers;
float g_kinoko_audio_master_volume = 1.0f;
// The original C ABI publishes the currently selected BGM handle here. The
// track pool owns playback resources; this slot is only its active identity.
// Commands and worker retirement access it under audio_workers.lock.
int32_t& active_bgm_handle() { return active_bgm_slot; }
bool packed_sound_assets() { return packed_assets_slot != 0; }
uint32_t audio_update_worker(void*) { return run_audio_update_worker(); }
uint32_t audio_loader_worker(void*) { return run_audio_loader_worker(); }
}
static void kinoko_trace_audio_text(const char *label, const char *value);
static int32_t kinoko_audio_volume_db(float gain);
static int kinoko_create_secondary_buffer(const WaveHeader* format,
                                          uint32_t buffer_bytes,
                                          OutputBufferPtr* result);
static int kinoko_read_asset_bytes(const char *path,
                                   unsigned char **data,
                                   uint32_t *size);
static uint32_t kinoko_bgm_read_u32(const unsigned char *bytes);
static int kinoko_bgm_read_loop_points(const char *path,
                                       uint32_t *loop_start,
                                       uint32_t *loop_end);
static int kinoko_decode_bgm(const char *path,
                             short **samples,
                             uint32_t *sample_bytes,
                             uint32_t *sample_rate,
                             uint16_t *channels);
static int kinoko_fill_output_buffer(OutputBuffer *buffer,
                                     const void *samples,
                                     uint32_t sample_bytes);
static void kinoko_set_output_volume(OutputBuffer* buffer, float gain);
static void kinoko_bgm_write_guard(void *memory, uint32_t size);
static int kinoko_bgm_check_guard(const void *memory, uint32_t size);
static void kinoko_bgm_release_state(BgmTrack *track);
static BgmTrack *kinoko_bgm_find_track(uint32_t handle);
static void kinoko_bgm_apply_state_volume(BgmTrack *track,
                                          float gain);
static int kinoko_bgm_write_buffer(BgmTrack *track,
                                   const void *samples, uint32_t bytes);
static int kinoko_bgm_decode_loop_frames(BgmTrack *track,
                                         short *output,
                                         uint32_t requested_frames);
static uint32_t kinoko_bgm_decode_chunk(BgmTrack *track,
                                     unsigned char *output, uint32_t bytes);
static int kinoko_bgm_fill_chunk(BgmTrack *track, uint32_t bytes);
static void kinoko_bgm_release_track_locked(void);
static void kinoko_bgm_release_track(void);
static void kinoko_bgm_release_all_tracks_locked(void);
static void kinoko_bgm_release_all_tracks(void);
static void kinoko_se_entries_release(void);
static void kinoko_se_pool_release(void);
static int kinoko_se_parse_wave_asset(const char *path,
                                      WaveHeader *format,
                                      unsigned char **samples,
                                      uint32_t *sample_bytes);
static int kinoko_se_replace_extension(const char *source, char *path,
                                       size_t path_size);
static int kinoko_se_load_entry(int id, const char *source);
static int kinoko_se_pool_initialize(void);
static void kinoko_se_pool_set_volume(float gain);
static void kinoko_bgm_apply_track_volume(float gain);
static void kinoko_bgm_update_fade_locked(void);
void kinoko_bgm_update_fade(void);
static void kinoko_bgm_begin_fade_locked(BgmTrack *track,
                                         uint32_t duration, float target,
                                         uint32_t start_delay, bool retire_after_fade = false);
static void kinoko_bgm_begin_fade(uint32_t duration, float target);
static void kinoko_bgm_begin_fade_for_handle(uint32_t handle,
                                             uint32_t duration,
                                             uint32_t start_delay,
                                             float target, bool retire_after_fade = false);
static void kinoko_bgm_stop_for_handle(uint32_t handle);
static void kinoko_bgm_release_for_handle(uint32_t handle);
static void retire_playback_request(uint32_t handle);
static int kinoko_bgm_prepare_track_default_math(uint32_t handle, const char *path,
                                    int looping, float32_t volume);
static int kinoko_bgm_prepare_track(uint32_t handle, const char *path,
                                    int looping, float32_t volume);
static void kinoko_bgm_process_pending_locked(void);
static void kinoko_bgm_start_track(BgmTrack *track);
static void kinoko_bgm_service_track(BgmTrack *track);
static void kinoko_bgm_service_all_locked(void);
static void kinoko_bgm_archive_current_track(void);
static void kinoko_bgm_stop(int reset_position);
static ManagerRecord* kinoko_audio_manager_this() noexcept;
static bool kinoko_audio_manager_list_init(QueueRecord& queue);
static void kinoko_audio_list_push(HandleQueue* list, std::uint32_t value);
static bool kinoko_audio_list_pop(HandleQueue* list, std::uint32_t* value);
static const char* kinoko_audio_buffer_path(const BufferRecord* buffer) noexcept;
static void kinoko_audio_buffer_initialize(BufferRecord* buffer) noexcept;
static BufferRecord* kinoko_audio_handle_lookup(HandleTable* manager,
                                               std::uint32_t handle);
static bool kinoko_audio_handle_create(HandleTable* manager, std::uint32_t* output);
static void kinoko_audio_manager_construct();
static std::uint32_t* allocate_playback_handle(ManagerRecord* manager,
                                              std::uint32_t* output);
static int32_t prepare_playback_request(ManagerRecord* this_ptr,
                                          int32_t handle,
                                          const char* source,
                                          int32_t buffer_flag,
                                          int32_t queue_mode,
                                          float32_t volume);
static int32_t schedule_playback_start(ManagerRecord* this_ptr,
                                          int32_t handle,
                                          int32_t delay);
static int32_t fade_out_playback(ManagerRecord* this_ptr,
                                          int32_t handle,
                                          int32_t duration,
                                          int32_t start_delay,
                                          float32_t target);
static void kinoko_loadse_blob(const char *source);

// The ABI records are table-owned allocations. Request/fade queues carry only
// handles; they must never free a BufferRecord or a decoder a second time.
static void kinoko_audio_clear_queue(HandleQueue*& head) noexcept {
    delete std::exchange(head,nullptr);
}
static void kinoko_audio_clear_handle_allocations(HandleTable& table) noexcept {
    delete std::exchange(table.storage,nullptr);
    kinoko_audio_clear_queue(table.live_handles);
}
static void kinoko_audio_manager_destroy() noexcept {
    if (!g_kinoko_audio_manager_initialized) return;
    auto& state = g_kinoko_audio_manager_state;
    kinoko_audio_clear_queue(state.active.head);
    kinoko_audio_clear_queue(state.pending.head);
    kinoko_audio_clear_queue(state.retired.head);
    kinoko_audio_clear_handle_allocations(state.handles);
    state = ManagerRecord{};
    g_kinoko_audio_manager_initialized = 0;
}

static void kinoko_trace_audio_text(const char *label, const char *value)
{
    char message[512];

    if (label == NULL || value == NULL)
        return;
    SDL_snprintf(message, sizeof(message), "%s:%s", label, value);
    kinoko_trace(message);
}

static int32_t kinoko_audio_volume_db(float gain)
{
    double value;

    if (!(gain > 0.0020000001f))
        return -10000;
    value = 3322.0001220703125 * log10((double)gain);
    if (value < -10000.0)
        return -10000;
    if (value > 0.0)
        return 0;
    return (int32_t)value;
}




static int kinoko_create_secondary_buffer(const WaveHeader* format,
                                          uint32_t bytes, OutputBufferPtr* result) {
    if (!result) return 0;
    result->reset();
    if (!g_audio_device || !format || format->wFormatTag != pcm_format_tag ||
        format->nBlockAlign != format->nChannels * (format->wBitsPerSample / 8)) return 0;
    *result = g_audio_device->create({format->nSamplesPerSec,format->nChannels,format->wBitsPerSample},bytes);
    return *result ? 1 : 0;
}


static int kinoko_read_asset_bytes(const char *path,
                                   unsigned char **data,
                                   uint32_t *size)
{
    KinokoArchiveReader *reader_slot = nullptr;
    KinokoArchiveReader *reader;
    uint32_t asset_size;
    unsigned char *contents;

    if (data == NULL || size == NULL || path == NULL)
        return 0;
    *data = NULL;
    *size = 0;
    if (!kinoko_reader_open(&reader_slot, path))
        return 0;

    reader = reader_slot;
    if (reader == NULL) {
        kinoko_reader_close(reader);
        return 0;
    }
    asset_size = kinoko_reader_size(reader);
    if (asset_size == 0) {
        kinoko_reader_close(reader);
        return 0;
    }

    contents = (unsigned char *)malloc(asset_size);
    if (contents == NULL ||
        !kinoko_reader_read_exact(reader_slot, contents, asset_size)) {
        free(contents);
        kinoko_reader_close(reader);
        return 0;
    }
    kinoko_reader_close(reader);
    *data = contents;
    *size = asset_size;
    return 1;
}

static uint32_t kinoko_bgm_read_u32(const unsigned char *bytes)
{
    return (uint32_t)bytes[0] |
           ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) |
           ((uint32_t)bytes[3] << 24);
}

static int kinoko_bgm_read_loop_points(const char *path,
                                       uint32_t *loop_start,
                                       uint32_t *loop_end)
{
    char sidecar[asset_path_capacity];
    unsigned char *data = NULL;
    uint32_t size = 0;
    uint32_t start = 0;
    uint32_t length = 0;
    uint32_t index;
    size_t path_length;

    if (path == NULL || loop_start == NULL || loop_end == NULL)
        return 0;
    path_length = strlen(path);
    if (path_length < 4 || path_length >= sizeof(sidecar))
        return 0;
    memcpy(sidecar, path, path_length + 1);
    sidecar[path_length - 3] = 's';
    sidecar[path_length - 2] = 'f';
    sidecar[path_length - 1] = 'l';
    if (!kinoko_read_asset_bytes(sidecar, &data, &size))
        return 0;

    for (index = 0; index + 8 <= size; ++index) {
        const unsigned char *chunk = data + index;
        uint32_t chunk_size = kinoko_bgm_read_u32(chunk + 4);

        if (memcmp(chunk, "cue ", 4) == 0 && chunk_size >= 28 &&
            chunk_size <= size - index - 8 &&
            kinoko_bgm_read_u32(chunk + 8) != 0) {
            const unsigned char *cue_point = chunk + 12;
            start = kinoko_bgm_read_u32(cue_point + 4);
        }
        if (memcmp(chunk, "ltxt", 4) == 0 && chunk_size >= 8 &&
            chunk_size <= size - index - 8)
            length = kinoko_bgm_read_u32(chunk + 12);
    }
    free(data);
    if (start == 0 || length == 0 || start > UINT32_MAX - length)
        return 0;
    *loop_start = start;
    *loop_end = start + length;
    return *loop_end > *loop_start;
}

static int kinoko_decode_bgm(const char *path,
                             short **samples,
                             uint32_t *sample_bytes,
                             uint32_t *sample_rate,
                             uint16_t *channels)
{
    unsigned char *encoded = NULL;
    uint32_t encoded_size = 0;
    std::unique_ptr<VorbisDecoder> decoder;
    VorbisDecoder::Format info;
    unsigned int frame_count;
    size_t short_count;
    short *decoded = NULL;
    int error = 0;
    int frame_cursor = 0;
    int frame_total;

    if (samples == NULL || sample_bytes == NULL || sample_rate == NULL ||
        channels == NULL)
        return 0;
    *samples = NULL;
    *sample_bytes = 0;
    *sample_rate = 0;
    *channels = 0;
    if (!kinoko_read_asset_bytes(path, &encoded, &encoded_size))
        return 0;

    decoder = VorbisDecoder::open(encoded, encoded_size, error);
    if (decoder == NULL) {
        free(encoded);
        kinoko_trace_i32("audio:vorbis-open-error", error);
        return 0;
    }
    info = decoder->format();
    frame_count = static_cast<unsigned int>(decoder->frame_count());
    if (info.channels <= 0 || info.channels > 8 || info.sample_rate == 0 ||
        frame_count == 0) {
        decoder.reset();
        free(encoded);
        return 0;
    }

    short_count = (size_t)frame_count * (size_t)info.channels;
    if (short_count > (size_t)0x7fffffff ||
        short_count > (size_t)0xffffffffu / sizeof(short)) {
        decoder.reset();
        free(encoded);
        return 0;
    }
    decoded = (short *)malloc(short_count * sizeof(short));
    if (decoded == NULL) {
        decoder.reset();
        free(encoded);
        return 0;
    }

    frame_total = (int)frame_count;
    while (frame_cursor < frame_total) {
        int remaining_frames = frame_total - frame_cursor;
        int got = decoder->read_frames(decoded +
            (size_t)frame_cursor * (size_t)info.channels, remaining_frames);
        if (got <= 0)
            break;
        frame_cursor += got;
    }
    decoder.reset();
    free(encoded);
    if (frame_cursor <= 0) {
        free(decoded);
        return 0;
    }

    *samples = decoded;
    *sample_bytes = (uint32_t)((size_t)frame_cursor *
                            (size_t)info.channels * sizeof(short));
    *sample_rate = info.sample_rate;
    *channels = (uint16_t)info.channels;
    return 1;
}

static int kinoko_fill_output_buffer(OutputBuffer* buffer,const void* samples,uint32_t bytes) {
    return buffer && samples && bytes && buffer->write(0,samples,bytes);
}

static void kinoko_set_output_volume(OutputBuffer* buffer, float gain) {
    if (buffer) buffer->volume_db(kinoko_audio_volume_db(gain));
}


static void kinoko_bgm_write_guard(void *memory, uint32_t size)
{
    uint32_t index;
    unsigned char *bytes = (unsigned char *)memory;

    if (bytes == NULL)
        return;
    for (index = 0; index < RETDEC_BGM_GUARD_BYTES; ++index)
        bytes[size + index] = 0xA5u;
}

static int kinoko_bgm_check_guard(const void *memory, uint32_t size)
{
    uint32_t index;
    const unsigned char *bytes = (const unsigned char *)memory;

    if (bytes == NULL)
        return 0;
    for (index = 0; index < RETDEC_BGM_GUARD_BYTES; ++index) {
        if (bytes[size + index] != 0xA5u)
            return 0;
    }
    return 1;
}

static void kinoko_bgm_release_state(BgmTrack* track) {
    if (!track) return;
    if (track->buffer) { track->buffer->stop(); track->buffer.reset(); }
    track->decoder.reset(); // decoder borrows encoded_data
    track->encoded_data.reset();track->decoded_samples.reset();track->decode_scratch.reset();
    *track=BgmTrack{};
}

static BgmTrack *kinoko_bgm_find_track(uint32_t handle)
{
    int index;

    if (handle == 0)
        return NULL;
    if (g_kinoko_bgm_track.buffer.get() != NULL &&
        g_kinoko_bgm_track.handle == handle)
        return &g_kinoko_bgm_track;
    for (auto& track : fading_tracks)
        if (track.buffer && track.handle == handle) return &track;
    return NULL;
}

static void kinoko_bgm_apply_state_volume(BgmTrack *track,
                                          float gain)
{
    float effective_gain;

    if (track == NULL || track->buffer.get() == NULL)
        return;
    track->volume = gain;
    effective_gain = gain * g_kinoko_audio_master_volume;
    kinoko_set_output_volume(track->buffer.get(), effective_gain);
}

static int kinoko_bgm_write_buffer(BgmTrack* track,const void* samples,uint32_t bytes) {
    if (!track || !track->buffer || !samples || !bytes || !track->buffer_bytes || bytes>track->buffer_bytes) return 0;
    if (!track->buffer->write(track->write_offset,samples,bytes)) return 0;
    track->write_offset=(track->write_offset+bytes)&(track->buffer_bytes-1);
    return 1;
}

static int kinoko_bgm_decode_loop_frames(BgmTrack *track,
                                         short *output,
                                         uint32_t requested_frames)
{
    uint32_t request_frames;
    uint32_t seek_frame;
    int got;

    if (track == NULL || track->decoder.get() == NULL || output == NULL ||
        requested_frames == 0)
        return 0;

    /* 412240 reads at most 4096 PCM bytes, then seeks past the loop start
       by any overshoot.  Track delivered samples, not decoder read-ahead. */
    request_frames = 4096u / ((uint32_t)track->channels * sizeof(short));
    if (request_frames > requested_frames)
        request_frames = requested_frames;
    got = track->decoder->read_frames(output, static_cast<int>(request_frames));
    if (got > 0) {
        track->source_frame += (uint32_t)got;
        if (track->source_frame <= track->loop_end_frame)
            return got;
        seek_frame = track->source_frame - track->loop_end_frame +
                     track->loop_start_frame;
        if (!track->decoder->seek_frame(seek_frame)) {
            track->source_ended = 1;
            return got;
        }
        track->source_frame = seek_frame;
        kinoko_trace_i32("bgm:loop-seek-frame", (int32_t)seek_frame);
    }
    return got;
}

static uint32_t kinoko_bgm_decode_chunk(BgmTrack *track,
                                     unsigned char *output, uint32_t bytes)
{
    uint32_t requested_frames;
    uint32_t written_frames = 0;
    int channels;

    if (track == NULL || track->decoder.get() == NULL || output == NULL ||
        bytes == 0)
        return 0;
    channels = track->channels;
    if (channels <= 0 || channels > RETDEC_BGM_MAX_CHANNELS)
        return 0;
    /* The original 412240 supplies ov_read with (little-endian, 2 bytes,
       signed) and a 4096-byte limit. Let upstream perform its own PCM
       clipping/conversion; do not duplicate the codec's floating-point path. */
    requested_frames = bytes / ((uint32_t)channels * sizeof(short));
    while (written_frames < requested_frames) {
        int got;
        short *destination = (short *)output +
            (size_t)written_frames * (size_t)channels;

        if (track->looping && track->loop_end_frame >
                track->loop_start_frame) {
            got = kinoko_bgm_decode_loop_frames(
                track, destination, requested_frames - written_frames);
        } else {
            got = track->decoder->read_frames(destination, static_cast<int>(
                (std::min<uint32_t>)(requested_frames - written_frames, 4096u / (channels * sizeof(short)))));
        }
        if (got <= 0) {
            if (!track->looping || track->source_ended) {
                if (!track->source_ended)
                    kinoko_trace_i32("bgm:source-ended", (int32_t)track->handle);
                track->source_ended = 1;
                break;
            }
            if (!track->decoder->seek_frame(0)) {
                track->source_ended = 1;
                break;
            }
            track->source_frame = 0;
            continue;
        }
        written_frames += (uint32_t)got;
    }
    return written_frames * (uint32_t)channels * sizeof(short);
}

static int kinoko_bgm_fill_chunk(BgmTrack *track, uint32_t bytes)
{
    uint32_t decoded;

    if (track == NULL || track->decoded_samples.get() == NULL || bytes == 0 ||
        bytes > RETDEC_BGM_CHUNK_BYTES)
        return 0;
    if (!kinoko_bgm_check_guard(track->decode_scratch.get(),
                                (RETDEC_BGM_CHUNK_BYTES / sizeof(short)) *
                                RETDEC_BGM_MAX_CHANNELS * sizeof(short)) ||
        !kinoko_bgm_check_guard(track->decoded_samples.get(),
                                RETDEC_BGM_CHUNK_BYTES)) {
        kinoko_trace("bgm:decode-guard-before-failed");
        return 0;
    }
    decoded = kinoko_bgm_decode_chunk(track, (unsigned char *)
                                      track->decoded_samples.get(), bytes);
    if (decoded < bytes)
        memset((unsigned char *)track->decoded_samples.get() + decoded, 0,
               bytes - decoded);
    if (!kinoko_bgm_check_guard(track->decode_scratch.get(),
                                (RETDEC_BGM_CHUNK_BYTES / sizeof(short)) *
                                RETDEC_BGM_MAX_CHANNELS * sizeof(short)) ||
        !kinoko_bgm_check_guard(track->decoded_samples.get(),
                                RETDEC_BGM_CHUNK_BYTES)) {
        kinoko_trace("bgm:decode-guard-after-failed");
        return 0;
    }
#if defined(RETDEC_DIAGNOSTIC_NO_BGM_WRITE)
    kinoko_trace("bgm:write-skipped");
    return 1;
#else
    if (!kinoko_bgm_write_buffer(track, track->decoded_samples.get(), bytes))
        return 0;
    return 1;
#endif
}

static void kinoko_bgm_release_track_locked(void)
{
    kinoko_bgm_release_state(&g_kinoko_bgm_track);
}

static void kinoko_bgm_release_track(void)
{
    CriticalLock lock(&audio_workers.lock);
    kinoko_bgm_release_track_locked();

}

static void kinoko_bgm_release_all_tracks_locked(void)
{
    int index;

    kinoko_bgm_release_state(&g_kinoko_bgm_track);
    for (auto& track : fading_tracks) kinoko_bgm_release_state(&track);
    fading_tracks.clear();
    active_bgm_handle() = 0;
}

static void kinoko_bgm_release_all_tracks(void)
{
    CriticalLock lock(&audio_workers.lock);
    kinoko_bgm_release_all_tracks_locked();

}

static void kinoko_se_entries_release() {
    for (int index = 0; index < g_kinoko_se_entry_count; ++index) {
        auto& entry = g_kinoko_se_entries[index];
        if (entry.buffer) entry.buffer->stop();
        entry.buffer.reset();
        entry.buffer_bytes = 0;
    }
    for (auto& entry : g_kinoko_se_entries) entry = SoundEntry{};
    g_kinoko_se_entry_count = 0;
}

static void kinoko_se_pool_release() {
    kinoko_se_entries_release();
    for (auto& slot : g_kinoko_se_pool.stream_slots) slot = SoundSlot{};
    g_kinoko_se_pool.initialized = 0;
}

static int kinoko_se_parse_wave_asset(const char *path,
                                      WaveHeader *format,
                                      unsigned char **samples,
                                      uint32_t *sample_bytes)
{
    if (!path || !format || !samples || !sample_bytes) return 0;
    *samples = nullptr;
    *sample_bytes = 0;
    std::memset(format, 0, sizeof(*format));
    unsigned char *raw = nullptr;
    uint32_t size = 0;
    if (!kinoko_read_asset_bytes(path, &raw, &size)) return 0;
    kinoko::memory::Allocation<unsigned char> data(raw);

    const size_t path_length = std::strlen(path);
    if (path_length >= 4 && SDL_strcasecmp(path + path_length - 4, ".cv3") == 0) {
        // Packed SE: WaveHeader + uint32_t byte count + PCM payload.
        if (size < 22) return 0;
        std::memcpy(format, data.get(), sizeof(*format));
        const uint32_t payload_bytes = kinoko_bgm_read_u32(data.get() + 18);
        if (!payload_bytes || payload_bytes > size - 22 ||
            format->wFormatTag != 1 || !format->nChannels ||
            !format->nSamplesPerSec || !format->nBlockAlign ||
            !format->wBitsPerSample) return 0;
        *samples = static_cast<unsigned char *>(std::malloc(payload_bytes));
        if (!*samples) return 0;
        std::memcpy(*samples, data.get() + 22, payload_bytes);
        *sample_bytes = payload_bytes;
        return 1;
    }

    // Loose RIFF/WAVE allows metadata chunks between fmt and data. A malformed
    // chunk aborts rather than looking for a later data chunk.
    if (size < 12 || std::memcmp(data.get(), "RIFF", 4) != 0 ||
        std::memcmp(data.get() + 8, "WAVE", 4) != 0) return 0;
    uint32_t offset = 12;
    bool have_format = false;
    while (offset <= size && size - offset >= 8) {
        const unsigned char *chunk = data.get() + offset;
        const uint32_t chunk_bytes = kinoko_bgm_read_u32(chunk + 4);
        const uint32_t available = size - offset - 8;
        if (chunk_bytes > available) return 0;
        if (std::memcmp(chunk, "fmt ", 4) == 0 && chunk_bytes >= 16) {
            std::memset(format, 0, sizeof(*format));
            std::memcpy(format, chunk + 8,
                        chunk_bytes >= sizeof(*format) ? sizeof(*format) : chunk_bytes);
            have_format = format->wFormatTag == 1 && format->nChannels &&
                format->nSamplesPerSec && format->nBlockAlign && format->wBitsPerSample;
        } else if (std::memcmp(chunk, "data", 4) == 0 && have_format) {
            *samples = static_cast<unsigned char *>(std::malloc(chunk_bytes));
            if (!*samples) return 0;
            std::memcpy(*samples, chunk + 8, chunk_bytes);
            *sample_bytes = chunk_bytes;
            return chunk_bytes != 0;
        }
        offset += 8 + chunk_bytes + (chunk_bytes & 1u);
    }
    return 0;
}

static int kinoko_se_replace_extension(const char *source, char *path,
                                       size_t path_size)
{
    size_t length;

    if (source == NULL || path == NULL || path_size == 0)
        return 0;
    length = strlen(source);
    if (length + 1 > path_size)
        return 0;
    memcpy(path, source, length + 1);
    if (packed_sound_assets() && length >= 4 &&
        SDL_strcasecmp(path + length - 4, ".wav") == 0) {
        path[length - 3] = 'c';
        path[length - 2] = 'v';
        path[length - 1] = '3';
    }
    return 1;
}

static int kinoko_se_load_entry(int id, const char *source)
{
    char path[asset_path_capacity];
    WaveHeader format;
    unsigned char *samples = NULL;
    uint32_t sample_bytes = 0;
    OutputBufferPtr buffer;

    int index;

    if (source == NULL || id < 0 ||
        !kinoko_se_replace_extension(source, path, sizeof(path)) ||
        !kinoko_se_parse_wave_asset(path, &format, &samples, &sample_bytes)) {
        kinoko_trace_i32("loadse:entry-failed", id);
        return 0;
    }
    if (!kinoko_create_secondary_buffer(&format, sample_bytes, &buffer) ||
        !kinoko_fill_output_buffer(buffer.get(), samples, sample_bytes)) {
        buffer.reset();
        free(samples);
        kinoko_trace_i32("loadse:buffer-failed", id);
        return 0;
    }
    free(samples);
    kinoko_set_output_volume(buffer.get(), g_kinoko_se_pool.master_volume);

    if (!buffer->seek(0)) {
        buffer.reset();
        return 0;
    }

    for (index = 0; index < g_kinoko_se_entry_count; ++index) {
        if (g_kinoko_se_entries[index].id == id) {
            g_kinoko_se_entries[index].buffer = std::move(buffer);
            g_kinoko_se_entries[index].buffer_bytes = sample_bytes;
            return 1;
        }
    }
    if (g_kinoko_se_entry_count >= RETDEC_SE_MAX_ENTRIES) {
        buffer.reset();
        return 0;
    }
    g_kinoko_se_entries[g_kinoko_se_entry_count].id = id;
    g_kinoko_se_entries[g_kinoko_se_entry_count].buffer = std::move(buffer);
    g_kinoko_se_entries[g_kinoko_se_entry_count].buffer_bytes = sample_bytes;
    ++g_kinoko_se_entry_count;
    kinoko_trace_i32("loadse:entry-loaded", id);
    return 1;
}

static int kinoko_se_pool_initialize(void)
{
    WaveHeader format;
    int index;
    int created = 0;

    if (g_kinoko_se_pool.initialized)
        return 1;
    g_kinoko_se_pool = SoundPool{};
    std::memset(&format, 0, sizeof(format));
    format.wFormatTag = 1;
    format.nChannels = 1;
    format.nSamplesPerSec = 44100;
    format.nAvgBytesPerSec = 88200;
    format.nBlockAlign = 2;
    format.wBitsPerSample = 16;

    for (index = 0; index < 32; ++index) {
        if (kinoko_create_secondary_buffer(&format, 0x40000,
                                            &g_kinoko_se_pool.stream_slots[index].buffer)) {
            g_kinoko_se_pool.stream_slots[index].buffer_bytes = 0x40000;
            g_kinoko_se_pool.stream_slots[index].in_use = 0;
            ++created;
        }
    }
    g_kinoko_se_pool.master_volume = 1.0f;
    g_kinoko_se_pool.initialized = 1;
    kinoko_trace_i32("40b520:secondary-created", created);
    return created != 0;
}

static void kinoko_se_pool_set_volume(float gain)
{
    int index;

    if (gain < 0.0f)
        gain = 0.0f;
    if (gain > 1.0f)
        gain = 1.0f;
    g_kinoko_se_pool.master_volume = gain;
    for (index = 0; index < 32; ++index)
        kinoko_set_output_volume(g_kinoko_se_pool.stream_slots[index].buffer.get(),
                                 gain);
}

static void kinoko_bgm_apply_track_volume(float gain)
{
    int index;

    if (gain < 0.0f)
        gain = 0.0f;
    if (gain > 1.0f)
        gain = 1.0f;
    g_kinoko_audio_master_volume = gain;
    kinoko_bgm_apply_state_volume(&g_kinoko_bgm_track,
                                  g_kinoko_bgm_track.volume);
    for (auto& track : fading_tracks)
        kinoko_bgm_apply_state_volume(&track, track.volume);
}

// Audio delays/durations use signed millisecond arguments. Compare deadlines
// within that half-range by elapsed ticks so uint32_t clock rollover is benign.
static bool audio_tick_after(uint32_t now, uint32_t deadline) {
    const uint32_t elapsed = now - deadline;
    return elapsed != 0 && elapsed <= INT32_MAX;
}
// 409C12..409CE6: ordinary fades never imply release, even at zero gain.
static void update_track_fade(BgmTrack& track, uint32_t now) {
    if (!track.buffer || !track.fade_duration || track.retirement_requested ||
        track.start_pending) return;
    if (track.fade_waiting) {
        if (!audio_tick_after(now, track.fade_started)) return;
        track.fade_waiting = false;
    }
    // Once running, retain the full elapsed range: polling can step beyond
    // INT32_MAX when finishing the longest supported fade.
    const uint32_t elapsed = now - track.fade_started;
    if (elapsed >= track.fade_duration) {
        kinoko_bgm_apply_state_volume(&track, track.fade_to);
        track.fade_duration = 0;
        track.retirement_requested = track.retire_after_fade;
    } else {
        const float ratio = static_cast<float>(elapsed) / track.fade_duration;
        kinoko_bgm_apply_state_volume(&track,
            track.fade_from + (track.fade_to - track.fade_from) * ratio);
    }
}
static void kinoko_bgm_update_fade_locked(void) {
    const uint32_t now = kinoko_clock_milliseconds();
    update_track_fade(g_kinoko_bgm_track, now);
    for (auto& track : fading_tracks) update_track_fade(track, now);
}

void kinoko_bgm_update_fade(void)
{
    CriticalLock lock(&audio_workers.lock);
    kinoko_bgm_update_fade_locked();

}

static void kinoko_bgm_begin_fade_locked(BgmTrack *track,
                                         uint32_t duration, float target,
                                         uint32_t start_delay, bool retire_after_fade)
{
    if (track == NULL || track->buffer.get() == NULL)
        return;
    // 4098AD changes gain immediately without replacing an existing envelope.
    if (duration == 0) {
        kinoko_bgm_apply_state_volume(track, target);
        return;
    }
    track->retire_after_fade = retire_after_fade;
    track->fade_from = track->volume;
    track->fade_to = target;
    track->fade_started = kinoko_clock_milliseconds() + start_delay;
    track->fade_duration = duration;
    track->fade_waiting = true;
}

static void kinoko_bgm_begin_fade(uint32_t duration, float target)
{
    CriticalLock lock(&audio_workers.lock);
    kinoko_bgm_update_fade_locked();
    kinoko_bgm_begin_fade_locked(&g_kinoko_bgm_track, duration, target, 0);

}

static void kinoko_bgm_begin_fade_for_handle(uint32_t handle,
                                             uint32_t duration,
                                             uint32_t start_delay,
                                             float target, bool retire_after_fade)
{
    CriticalLock lock(&audio_workers.lock);
    kinoko_bgm_update_fade_locked();
    kinoko_bgm_begin_fade_locked(kinoko_bgm_find_track(handle), duration,
                                 target, start_delay, retire_after_fade);

}

// Original 40A8D0 toggles the hardware state without rewinding the ring.
static void kinoko_bgm_toggle_pause(uint32_t handle) {
    CriticalLock lock(&audio_workers.lock);
    auto* track=kinoko_bgm_find_track(handle);
    if (!track || !track->buffer) return;
    if (track->buffer->playing()) {
        if (track->buffer->stop()) track->playing=0;
    } else if (track->buffer->play(true)) {
        track->started=track->playing=1;
    }
}

static void kinoko_bgm_stop_for_handle(uint32_t handle)
{
    BgmTrack *track;


    CriticalLock lock(&audio_workers.lock);
    track = kinoko_bgm_find_track(handle);
    if (track != NULL && track->buffer.get() != NULL) {

                    (track->buffer.get())->stop();
                    (track->buffer.get())->seek(0);
        track->started = 0;
        track->playing = 0;
        track->play_offset = 0;
    }

}

static void kinoko_bgm_release_for_handle(uint32_t handle)
{
    BgmTrack *track;

    CriticalLock lock(&audio_workers.lock);
    track = kinoko_bgm_find_track(handle);
    if (track != NULL) track->retirement_requested = true;
    retire_playback_request(handle);
    if (handle == active_bgm_handle())
        active_bgm_handle() = 0;

}

static int kinoko_bgm_prepare_track_default_math(uint32_t handle, const char *path,
                                    int looping, float32_t volume)
{
    unsigned char *encoded = NULL;
    uint32_t encoded_size = 0;
    std::unique_ptr<VorbisDecoder> decoder;
    VorbisDecoder::Format info;
    int error = 0;
    BgmTrack *track = &g_kinoko_bgm_track;
    OutputBufferPtr buffer;
    unsigned char *scratch = NULL;
    short *decoded_scratch = NULL;
    WaveHeader format;

    kinoko_trace_audio_text("bgm:prepare-path", path);
    kinoko_trace_i32("bgm:prepare-handle", (int32_t)handle);
    if (path == NULL || !g_audio_device || handle == 0 ||
        track->buffer.get() != NULL)
        return 0;
    if (!kinoko_read_asset_bytes(path, &encoded, &encoded_size)) {
        kinoko_trace("bgm:asset-read-failed");
        return 0;
    }
    kinoko_trace_i32("bgm:encoded-bytes", (int32_t)encoded_size);
    decoder = VorbisDecoder::open(encoded, encoded_size, error);
    if (decoder == NULL) {
        free(encoded);
        kinoko_trace_i32("audio:vorbis-open-error", error);
        return 0;
    }
    info = decoder->format();
    kinoko_trace_i32("bgm:sample-rate", (int32_t)info.sample_rate);
    kinoko_trace_i32("bgm:channels", (int32_t)info.channels);
    if (info.sample_rate != 44100 || info.channels <= 0 ||
        info.channels > RETDEC_BGM_MAX_CHANNELS) {
        decoder.reset();
        free(encoded);
        kinoko_trace("audio:unsupported-vorbis-format");
        return 0;
    }

    std::memset(&format, 0, sizeof(format));
    format.wFormatTag = 1;
    format.nChannels = (uint16_t)info.channels;
    format.nSamplesPerSec = info.sample_rate;
    format.nBlockAlign = (uint16_t)(info.channels * sizeof(short));
    format.nAvgBytesPerSec = info.sample_rate * format.nBlockAlign;
    format.wBitsPerSample = 16;
    if (!kinoko_create_secondary_buffer(&format, RETDEC_BGM_BUFFER_BYTES,
                                        &buffer)) {
        kinoko_trace("bgm:buffer-create-failed");
        decoder.reset();
        free(encoded);
        return 0;
    }
    scratch = (unsigned char *)malloc(
        (RETDEC_BGM_CHUNK_BYTES / sizeof(short)) *
        RETDEC_BGM_MAX_CHANNELS * sizeof(short) + RETDEC_BGM_GUARD_BYTES);
    if (scratch != NULL)
        decoded_scratch = (short *)malloc(RETDEC_BGM_CHUNK_BYTES +
                                          RETDEC_BGM_GUARD_BYTES);
    if (scratch == NULL || decoded_scratch == NULL) {
        kinoko_trace("bgm:scratch-alloc-failed");
        buffer.reset();
        free(scratch);
        free(decoded_scratch);
        decoder.reset();
        free(encoded);
        return 0;
    }
    kinoko_bgm_write_guard(
        scratch,
        (RETDEC_BGM_CHUNK_BYTES / sizeof(short)) *
        RETDEC_BGM_MAX_CHANNELS * sizeof(short));
    kinoko_bgm_write_guard(decoded_scratch, RETDEC_BGM_CHUNK_BYTES);
    *track = BgmTrack{};
    track->handle = handle;
    track->buffer = std::move(buffer);
    track->buffer_bytes = RETDEC_BGM_BUFFER_BYTES;
    track->encoded_data.reset(encoded);
    track->encoded_bytes = encoded_size;
    track->decode_scratch.reset((short *)scratch);
    track->decoded_samples.reset(decoded_scratch);
    track->decoder = std::move(decoder);
    track->sample_rate = info.sample_rate;
    track->channels = (uint16_t)info.channels;
    track->looping = looping != 0;
    /* 412203 always loads SFL markers, overriding the whole-file fallback
       selected by the PlayBgm argument, including when that argument is 0. */
    if (kinoko_bgm_read_loop_points(path, &track->loop_start_frame,
                                    &track->loop_end_frame))
        track->looping = 1;
    kinoko_trace_i32("bgm:looping", track->looping);
    kinoko_trace_i32("bgm:loop-start-frame", (int32_t)track->loop_start_frame);
    kinoko_trace_i32("bgm:loop-end-frame", (int32_t)track->loop_end_frame);
    track->volume = volume;
    track->write_offset = 0;
    track->write_window_start = 0;
    track->play_offset = 0;
    track->buffered_bytes = 0;

    /* 4096D0 creates the 1 MiB stream buffer and 4099C0 supplies one 0x8000
       byte block before playback.  The worker keeps the ring filled after
       that initial block. */
    kinoko_trace("bgm:initial-fill");
    if (!kinoko_bgm_fill_chunk(track, RETDEC_BGM_CHUNK_BYTES)) {
        kinoko_trace("bgm:initial-fill-failed");
        kinoko_bgm_release_track_locked();
        return 0;
    }
    track->buffered_bytes = RETDEC_BGM_CHUNK_BYTES;
    kinoko_bgm_apply_state_volume(track, track->volume);
    kinoko_trace("bgm:prepared");
    return 1;
}

static int kinoko_bgm_prepare_track(uint32_t handle, const char *path,
                                    int looping, float32_t volume)
{
    return kinoko_prepare_audio(kinoko_bgm_prepare_track_default_math,
                                handle, path, looping, volume);
}

static void retire_playback_request(uint32_t handle) {
    auto& manager = g_kinoko_audio_manager_state;
    if (!kinoko_audio_handle_lookup(&manager.handles, handle)) return;
    if (manager.active.head) manager.active.head->remove(handle);
    if (manager.retired.head && std::find(manager.retired.head->begin(),
            manager.retired.head->end(), handle) == manager.retired.head->end())
        manager.retired.head->push_back(handle);
    audio_workers.notify_loader();
}

static void release_retired_requests_locked() {
    auto& manager = g_kinoko_audio_manager_state;
    uint32_t handle;
    while (kinoko_audio_list_pop(manager.retired.head, &handle)) {
        if (auto* track = kinoko_bgm_find_track(handle)) kinoko_bgm_release_state(track);
        if (kinoko_audio_handle_lookup(&manager.handles, handle)) {
            manager.handles.storage->buffers[handle & 0xffffu].reset();
            manager.handles.live_handles->remove(handle);
            --manager.handles.live_count;
        }
        fading_tracks.remove_if([](const BgmTrack& track) { return !track.buffer; });
        if (static_cast<uint32_t>(active_bgm_handle()) == handle) active_bgm_handle() = 0;
    }
}

static void kinoko_bgm_process_pending_locked(void)
{
    auto* list = g_kinoko_audio_manager_state.pending.head;
    std::uint32_t handle;

    while (kinoko_audio_list_pop(list, &handle)) {
        BufferRecord* buffer = kinoko_audio_handle_lookup(
            &kinoko_audio_manager_this()->handles, (uint32_t)handle);
        const char *path;
        float volume;
        int looping;
        BgmTrack *track;

        if (buffer == 0)
            continue;
        path = kinoko_audio_buffer_path(buffer);
        kinoko_trace_audio_text("bgm:queued-path", path);
        volume = buffer->volume;
        looping = buffer->looping;
        if (path == NULL)
            continue;

        kinoko_bgm_update_fade_locked();
        kinoko_bgm_archive_current_track();
        if (!kinoko_bgm_prepare_track((uint32_t)handle, path, looping, volume)) {
            retire_playback_request(handle);
            continue;
        }
        buffer->ready = 1;
        track = &g_kinoko_bgm_track;
        track->start_time = buffer->start_time;
        track->start_pending = buffer->playback_state == 0;
        kinoko_audio_list_push(
            g_kinoko_audio_manager_state.active.head, handle);
    }
}

static void kinoko_bgm_start_track(BgmTrack* track) {
    if (!track || !track->buffer || track->started) return;
    if (!track->buffer->seek(0)) return;
    if (track->buffer->play(true)) {
        track->started=track->playing=1;track->play_offset=0;
    }
}

static void start_due_track(BgmTrack& track, uint32_t now) {
    if (track.started ||
        (track.start_pending && !audio_tick_after(now, track.start_time))) return;
    // A long playback delay may span the fade's intended start. Compare the
    // two scheduled deadlines before clearing the pending playback state.
    const bool fade_waited = track.start_pending &&
        !audio_tick_after(track.fade_started, track.start_time);
    kinoko_bgm_start_track(&track);
    track.start_time = 0;
    track.start_pending = false;
    if (fade_waited || audio_tick_after(now, track.fade_started)) {
        track.fade_started = now;
        track.fade_waiting = true;
    }
}

static void kinoko_bgm_service_track(BgmTrack *track)
{

    uint32_t play_cursor;
    uint32_t write_cursor;
    uint32_t consumed;
    uint32_t write_boundary;
    uint32_t write_limit;
    int in_write_window;

    if (track == NULL || track->buffer.get() == NULL)
        return;
    /* 409A11 stops a non-looping stream on the update after a short read.
       Waiting for the ring to drain can let the hardware read stale PCM. */
    if (track->source_ended && !track->looping) {
        kinoko_trace_i32("bgm:stop-at-eof", (int32_t)track->handle);
        track->retirement_requested = true;
        return;
    }
    if (!track->started) {
        const uint32_t now = kinoko_clock_milliseconds();
        start_due_track(*track, now);
        if (!track->started)
            return;
    }
    play_cursor = 0;
    write_cursor = 0;
    // SDL exposes the source bytes submitted to its converter. Both legacy
    // cursors use that synchronized boundary; queued PCM is already copied.
    play_cursor = write_cursor = static_cast<uint32_t>(track->buffer->position());
    if (track->started && track->play_offset == 0) {
        kinoko_trace_i32("bgm:play-cursor", (int32_t)play_cursor);
        kinoko_trace_i32("bgm:write-cursor", (int32_t)write_cursor);
    }
    play_cursor &= track->buffer_bytes - 1;
    write_cursor &= track->buffer_bytes - 1;
    consumed = play_cursor >= track->play_offset
        ? play_cursor - track->play_offset
        : track->buffer_bytes - track->play_offset + play_cursor;
    if (consumed > track->buffered_bytes)
        consumed = track->buffered_bytes;
    track->buffered_bytes -= consumed;
    track->play_offset = play_cursor;
    /* 4099C0 gates the next block with DirectSound's write cursor.  The two
       fields at 1340/1344 are the next and previous 0x8000-byte boundaries;
       advancing the previous boundary is what prevents a fast worker from
       repeatedly overwriting data ahead of the hardware cursor. */
    in_write_window = 0;
    if (write_cursor >= track->write_window_start) {
        write_limit = track->write_offset;
        if (write_limit <= track->write_window_start)
            write_limit += track->buffer_bytes;
        if (write_cursor < write_limit)
            in_write_window = 1;
    }
    if (in_write_window &&
        !(track->source_ended && !track->looping)) {
        write_boundary = track->write_offset;
        if (!kinoko_bgm_fill_chunk(track, RETDEC_BGM_CHUNK_BYTES))
            return;
        kinoko_trace_i32("bgm:service-filled", (int32_t)track->handle);
        track->write_window_start = write_boundary;
        track->buffered_bytes += RETDEC_BGM_CHUNK_BYTES;
    }
}

static void kinoko_bgm_service_all_locked(void)
{
#if !defined(RETDEC_DIAGNOSTIC_NO_BGM_SERVICE)
    kinoko_bgm_update_fade_locked();
    auto* active = g_kinoko_audio_manager_state.active.head;
    if (!active) return;
    // 40AAE0 traverses active handles, not every slot in the backing store.
    for (auto cursor = active->begin(); cursor != active->end();) {
        const auto handle = *cursor++;
        auto* track = kinoko_bgm_find_track(handle);
        if (!track) continue;
        if (!track->retirement_requested) kinoko_bgm_service_track(track);
        if (track->retirement_requested) retire_playback_request(handle);
    }
#endif
}

static void kinoko_bgm_archive_current_track(void) {
    if (!g_kinoko_bgm_track.buffer) return;
    // The BGM manager uses handle lists. The 32 fixed slots belong to the SE
    // pool, not to BGM: never evict an unrelated fading stream at slot 32.
    fading_tracks.emplace_back(std::move(g_kinoko_bgm_track));
    g_kinoko_bgm_track = BgmTrack{};
}

static void kinoko_bgm_stop(int reset_position)
{


    if (g_kinoko_bgm_track.buffer.get() == NULL)
        return;

            (g_kinoko_bgm_track.buffer.get())->stop();
    if (reset_position)
        (g_kinoko_bgm_track.buffer.get())->seek(0);
    g_kinoko_bgm_track.playing = 0;
}

static ManagerRecord* kinoko_audio_manager_this() noexcept {
    return &g_kinoko_audio_manager_state;
}


static bool kinoko_audio_manager_list_init(QueueRecord& queue) {
    try { queue.head=new HandleQueue;return true; } catch(const std::bad_alloc&) { return false; }
}
static void kinoko_audio_list_push(HandleQueue* list, std::uint32_t value) {
    if(list) list->push_back(value);
}
static bool kinoko_audio_list_pop(HandleQueue* list,std::uint32_t* value) {
    if(!list || list->empty()) return false;
    if(value) *value=list->front();list->pop_front();return true;
}

static const char* kinoko_audio_buffer_path(const BufferRecord* buffer) noexcept {
    return buffer ? buffer->path.c_str() : nullptr;
}


static void kinoko_audio_buffer_initialize(BufferRecord* buffer) noexcept {
    buffer->gain = 1.0f;
    buffer->playback_state = 3;
}


static BufferRecord* kinoko_audio_handle_lookup(HandleTable* manager,
                                               std::uint32_t handle) {
    if (!manager) return nullptr;
    const auto index = handle & 0xffffu;
    const auto generation = handle >> 16;
    if(!manager->storage || index>=manager->storage->buffers.size()) return nullptr;
    if(manager->storage->generations[index]!=generation) return nullptr;
    return manager->storage->buffers[index].get();
}

static bool kinoko_audio_handle_create(HandleTable* manager,std::uint32_t* output) {
    if(!manager || !output) return false;
    try {
        if(!manager->storage) manager->storage=new BufferStore;
        auto& store=*manager->storage;
        const size_t count=store.buffers.size();
        if(count>0xffffu) return false;
        auto buffer=std::make_unique<BufferRecord>();
        kinoko_audio_buffer_initialize(buffer.get());
        auto generation=(manager->next_generation+1)&0xffffu;
        if(!generation) generation=1;
        const uint32_t handle=static_cast<uint32_t>(count)|(generation<<16);
        store.buffers.reserve(count+1);store.generations.reserve(count+1);
        kinoko_audio_list_push(manager->live_handles,handle);
        store.generations.push_back(generation);store.buffers.push_back(std::move(buffer));
        manager->next_generation=generation;
        ++manager->live_count;*output=handle;return true;
    } catch(const std::bad_alloc&) { return false; }
}


static void kinoko_audio_manager_construct() {
    if (g_kinoko_audio_manager_initialized) return;
    auto& state = g_kinoko_audio_manager_state;
    state = ManagerRecord{};
    // Allocate every list before publishing the initialized manager.
    // A failed construction owns nothing and can be retried without leaks.
    QueueRecord handles{};
    if (!kinoko_audio_manager_list_init(handles) ||
        !kinoko_audio_manager_list_init(state.active) ||
        !kinoko_audio_manager_list_init(state.pending) ||
        !kinoko_audio_manager_list_init(state.retired)) {
        kinoko_audio_clear_queue(handles.head);
        kinoko_audio_clear_queue(state.active.head);
        kinoko_audio_clear_queue(state.pending.head);
        kinoko_audio_clear_queue(state.retired.head);
        state = ManagerRecord{};
        return;
    }
    state.handles.live_handles = handles.head;
    state.master_gain = state.stream_gain = 1.0f;
    g_kinoko_audio_manager_initialized = 1;
}


static std::uint32_t* allocate_playback_handle(ManagerRecord* manager,
                                              std::uint32_t* output) {
    CriticalLock lock(&audio_workers.lock);
    if (!output) return nullptr;
    *output = 0;
    if (!g_kinoko_audio_manager_initialized) kinoko_audio_manager_construct();
    if (g_kinoko_audio_manager_initialized)
        kinoko_audio_handle_create(&manager->handles, output);
    return output;
}


static int32_t prepare_playback_request(ManagerRecord* this_ptr,
                                          int32_t handle,
                                          const char* source,
                                          int32_t buffer_flag,
                                          int32_t queue_mode,
                                          float32_t volume)
{
    CriticalLock lock(&audio_workers.lock);
    BufferRecord* buffer;
    const char *path = source;
    uint32_t path_length;
    float32_t gain;
    int prepared = 0;

    kinoko_trace_audio_text("470220:request-path", path);
    kinoko_trace_i32("470220:request-queue", queue_mode);
    if (this_ptr == 0 || source == 0) {
        return 1;
    }
    buffer = kinoko_audio_handle_lookup(&this_ptr->handles,
                                        (uint32_t)handle);
    kinoko_trace_i32("470220:handle", handle);
    kinoko_trace_i32("470220:buffer", kinoko::script::diagnostic_address(buffer));
    if (buffer == 0) {
        return 1;
    }
    path_length = kinoko_safe_c_string_length(path);
    kinoko_trace_i32("470220:path-length", (int32_t)path_length);
    buffer->path.value->assign(path, path_length);
    kinoko_trace("470220:path-assigned");
    buffer->ready = 0;
    gain = this_ptr->stream_gain *
           this_ptr->master_gain;
    buffer->gain = gain;
    buffer->volume = volume;
    buffer->fade_to = gain;
    buffer->fade_from = gain;
    buffer->looping =
        (unsigned char)buffer_flag;
    buffer->fade_pending = 0;
    buffer->playback_state = 3;
    buffer->fade_started = 0;
    buffer->fade_duration = 0;
    buffer->successor = 0;

    if (queue_mode != 0) {
        kinoko_audio_list_push(
            g_kinoko_audio_manager_state.pending.head, handle);
        if (audio_workers.queue_event.get() != NULL)
            kinoko::runtime::signal(audio_workers.queue_event.get());
        return 1;
    }

    /* a5 == 0 is the original synchronous path: prepare the new buffer
       before it is inserted into the active list. */
    kinoko_bgm_update_fade_locked();
    kinoko_bgm_archive_current_track();
    prepared = kinoko_bgm_prepare_track(
        (uint32_t)handle, kinoko_audio_buffer_path(buffer),
        buffer_flag, volume);
    if (prepared) {
        buffer->ready = 1;
        kinoko_audio_list_push(
            g_kinoko_audio_manager_state.active.head, handle);
        kinoko_trace("470220:prepared-sync");
    } else {
        retire_playback_request(handle);
        kinoko_trace("470220:prepare-failed");
    }

    return 1;
}

// Caller holds the audio lock; the complete schedule uses one clock sample.
static int32_t schedule_playback_start_at(ManagerRecord* this_ptr,
                                          int32_t handle,
                                          int32_t delay, uint32_t now)
{
    BufferRecord* buffer;
    BgmTrack *track;
    uint32_t start_time;

    if (this_ptr == 0) {
        return 0;
    }
    kinoko_trace_i32("470220:start-delay", delay);
    buffer = kinoko_audio_handle_lookup(&this_ptr->handles,
                                        (uint32_t)handle);
    if (buffer == 0) {
        return 0;
    }
    track = kinoko_bgm_find_track((uint32_t)handle);
    buffer->playback_state = 0;
    if (delay != 0) {
        start_time = now + (uint32_t)delay;
        buffer->start_time = start_time;
        if (track != NULL) {
            track->start_time = start_time;
            track->start_pending = true;
        }
    } else {
        if (track != NULL &&
            buffer->ready != 0) {
            track->start_time = 0;
            track->start_pending = false;
            kinoko_bgm_start_track(track);
        } else {
            start_time = now;
            buffer->start_time = start_time;
        }
    }

    return 1;
}

static int32_t schedule_playback_start(ManagerRecord* manager, int32_t handle, int32_t delay) {
    CriticalLock lock(&audio_workers.lock);
    return schedule_playback_start_at(manager, handle, delay, kinoko_clock_milliseconds());
}

static int32_t fade_out_playback(ManagerRecord* this_ptr,
                                          int32_t handle,
                                          int32_t duration,
                                          int32_t start_delay,
                                          float32_t target)
{
    (void)this_ptr;
    (void)target;
    kinoko_bgm_begin_fade_for_handle((uint32_t)handle,
                                     duration > 0 ? (uint32_t)duration : 0,
                                     static_cast<uint32_t>(start_delay),
                                     0.0f, true);
    return 1;
}


int32_t kinoko_audio_start_workers(void) {
    if (audio_workers.initialized) return 1;
    audio_workers.queue_event.reset(make_event());
    audio_workers.stop_event.reset(make_event(true));
    if (!audio_workers.queue_event || !audio_workers.stop_event) {
        audio_workers.stop_and_join();
        kinoko_trace("40a3d0:audio-events-failed");
        return 0;
    }
    audio_workers.running.store(true);
    audio_workers.update_thread.start(audio_update_worker, nullptr, Priority::time_critical);
    audio_workers.loader_thread.start(audio_loader_worker);
    if (!audio_workers.update_thread || !audio_workers.loader_thread) {
        audio_workers.stop_and_join();
        kinoko_trace("40a3d0:audio-threads-failed");
        return 0;
    }
    audio_workers.initialized = true;
    kinoko_trace("40a3d0:audio-threads-ready");
    return 1;
}

int32_t kinoko_audio_stop_workers(void) {
    audio_workers.stop_and_join();
    // 40A460 joins before releasing active, pending and retired resources.
    CriticalLock lock(&audio_workers.lock);
    kinoko_bgm_release_all_tracks_locked();
    auto& manager = g_kinoko_audio_manager_state;
    for (auto* queue : {&manager.active, &manager.pending, &manager.retired}) {
        if (queue->head) queue->head->clear();
        queue->count = 0;
    }
    delete std::exchange(manager.handles.storage, nullptr);
    if (manager.handles.live_handles) manager.handles.live_handles->clear();
    manager.handles.live_count = 0;
    return 1;
}


int32_t kinoko_audio_set_bgm_volume(float gain) {
    CriticalLock lock(&audio_workers.lock);
    kinoko_bgm_update_fade_locked();
    kinoko_bgm_apply_track_volume(gain);

    return 1;
}

int32_t run_audio_update_worker(void) {
    while (audio_workers.is_running()) {
        if (audio_workers.stop_event.get() == NULL ||
            wait(audio_workers.stop_event.get(), 16) != wait_timeout)
            break;
        service_audio_tick();
    }
    return 0;
}

int32_t run_audio_loader_worker(void) {
    while (audio_workers.is_running()) {
        if (wait_any({audio_workers.queue_event.get(), audio_workers.stop_event.get()}) != 0)
            break;
        CriticalLock lock(&audio_workers.lock);
        if (audio_workers.is_running()) {
            kinoko_bgm_process_pending_locked();
            release_retired_requests_locked();
        }

    }
    return 0;
}

int32_t service_audio_tick(void) {
    if (!audio_workers.is_running())
        return 0;
    CriticalLock lock(&audio_workers.lock);
    kinoko_bgm_service_all_locked();
    return 0;
}


int32_t kinoko_audio_shutdown_resources(void) {
    kinoko_audio_stop_workers(); // join both workers before touching any owned resource
    kinoko_bgm_release_all_tracks();
    kinoko_se_pool_release();
    kinoko_audio_manager_destroy();
    return 1;
}

int32_t kinoko_audio_initialize_sound_pool(void) {
    return kinoko_se_pool_initialize();
}

int32_t kinoko_audio_set_sound_volume(float gain) {
    kinoko_se_pool_set_volume(gain);
    return 1;
}

int32_t kinoko_audio_initialize_device(void) {
    kinoko_audio_shutdown_resources();
    g_audio_device.reset();
    g_audio_device=open_sdl_output();
    if (!g_audio_device) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"SDL audio initialization failed",SDL_GetError(),nullptr);
        return 0;
    }
    return 1;
}


int32_t kinoko_audio_shutdown_device(void) {
    const int32_t existed=g_audio_device ? 1 : 0;
    kinoko_audio_shutdown_resources(); // joins workers, then releases all buffers
    g_audio_device.reset();
    return existed;
}


int32_t kinoko_audio_initialize_playback(void) {
    kinoko_trace("4701e0:audio-begin");
    kinoko_audio_initialize_sound_pool();
    kinoko_audio_set_sound_volume(0.80000001L);
    kinoko_audio_start_workers();
    int32_t result = kinoko_audio_set_bgm_volume(0.80000001L);
    kinoko_trace("4701e0:audio-ready");
    return result;
}

int32_t kinoko_audio_play_bgm(const char* path, int32_t a2, int32_t a3, int32_t a4) {
    // Publishing the prepared track and scheduling its start are one command:
    // the update worker must not start it before its requested delay is set.
    CriticalLock lock(&audio_workers.lock);
    auto* manager = kinoko_audio_manager_this();
    std::uint32_t new_handle = 0;

    (void)a3;
    if (active_bgm_handle() != 0)
        fade_out_playback(manager, active_bgm_handle(), 1000, 0, 1.0f);
    allocate_playback_handle(manager, &new_handle);
    active_bgm_handle() = new_handle;
    /* 470257 forwards arg_C, the fourth argument, as the loop flag. */
    prepare_playback_request(manager, active_bgm_handle(), path, a4, 0, 1.0f);
    schedule_playback_start(manager, active_bgm_handle(), a2);
    return 0;
}

int32_t kinoko_audio_play_bgm_margin(const char* path, int32_t a2, int32_t a3, int32_t a4,
                        int32_t a5) {
    CriticalLock lock(&audio_workers.lock);
    auto* manager = kinoko_audio_manager_this();
    std::uint32_t new_handle = 0;

    if (active_bgm_handle() != 0)
        fade_out_playback(manager, active_bgm_handle(), 1000, a3, 1.0f);
    allocate_playback_handle(manager, &new_handle);
    active_bgm_handle() = new_handle;
    prepare_playback_request(manager, active_bgm_handle(), path, a5, 0, 1.0f);
    schedule_playback_start(manager, active_bgm_handle(), a2);
    return 0;
}

int32_t kinoko_audio_pause_bgm(void) {
    CriticalLock lock(&audio_workers.lock);
    if (active_bgm_handle() != 0) {
        kinoko_bgm_toggle_pause((uint32_t)active_bgm_handle());
    }
    return 0;
}

int32_t kinoko_audio_fade_bgm(int32_t a1, int32_t a2) {
    CriticalLock lock(&audio_workers.lock);
    if (active_bgm_handle() != 0) {
        float target = (float)a2 / 100.0f;
        kinoko_bgm_begin_fade_for_handle((uint32_t)active_bgm_handle(),
                                         a1 > 0 ? (uint32_t)a1 : 0, 0,
                                         target);
    }
    return 0;
}

int32_t kinoko_audio_stop_bgm(void) {
    CriticalLock lock(&audio_workers.lock);
    if (active_bgm_handle() != 0) {
        uint32_t handle = (uint32_t)active_bgm_handle();
        kinoko_bgm_stop_for_handle(handle);
        kinoko_bgm_release_for_handle(handle);
    }
    return 0;
}

int32_t kinoko_audio_play_sound(int32_t id) {
    kinoko_trace_i32("470980:se-id",id);
    for (int index=0;index<g_kinoko_se_entry_count;++index) {
        const auto& entry=g_kinoko_se_entries[index];
        if (entry.id!=id) continue;
        auto* buffer=entry.buffer.get();
        if (!buffer) return 0;
        if (buffer->playing()) buffer->stop();
        if (!buffer->seek(0)) return 0;
        return buffer->play(false) ? 1 : 0;
    }
    return 0;
}


static void kinoko_loadse_blob(const char *source)
{
    char path[asset_path_capacity];
    size_t length;
    KinokoArchiveReader *reader_slot = nullptr;
    KinokoArchiveReader *reader;
    uint32_t size;
    unsigned char *blob;
    uint32_t index;
    unsigned char key = 0x8bu;
    unsigned char step = 0x71u;
    int loaded = 0;

    if (source == NULL)
        return;
    kinoko_se_entries_release();
    length = strlen(source);
    if (length < 4 || length + 1 > sizeof(path))
        return;
    memcpy(path, source, length + 1);
    if (SDL_strcasecmp(path + length - 4, ".csv") == 0) {
        path[length - 2] = 'v';
        path[length - 1] = '1';
    } else if (SDL_strcasecmp(path + length - 4, ".cv1") != 0) {
        return;
    }

    if (kinoko_reader_open(&reader_slot, path) == 0) {
        kinoko_trace("loadse:reader-failed");
        return;
    }
    reader = reader_slot;
    size = kinoko_reader_size(reader);
    kinoko::script::diagnostic_name("loadse:path", path);
    kinoko_trace_i32("loadse:size", (int32_t)size);
    if (size == 0 || size > 16u * 1024u * 1024u) {
        kinoko_reader_close(reader);
        return;
    }
    blob = (unsigned char *)malloc(size + 1u);
    if (blob != NULL && kinoko_reader_read_exact(reader_slot, blob, size)) {
        /* This is the same rolling transform used by sub_414930 before the
           CSV stream is handed to the original line parser. */
        for (index = 0; index < size; ++index) {
            blob[index] ^= key;
            key = (unsigned char)(key + step);
            step = (unsigned char)(step - 0x6bu);
        }
        blob[size] = 0;
        kinoko_trace("loadse:blob-read");

        /* se.cv1 is a small CSV table.  Its quoted filename is passed to
           CWaveBuffer::Load one row at a time, which creates the actual
           secondary buffer used later by PlaySE. */
        {
            char *cursor = (char *)blob;
            char *end = cursor + size;
            while (cursor < end) {
                char *line_end = (char *)memchr(cursor, '\n',
                                                (size_t)(end - cursor));
                char *field;
                char *path_start;
                char *path_end;
                char saved;
                char *number_end;
                long id;

                if (line_end == NULL)
                    line_end = end;
                *line_end = 0;
                field = cursor;
                while (*field == ' ' || *field == '\t' || *field == '\r')
                    ++field;
                if (*field != 0 && *field != '#') {
                    id = strtol(field, &number_end, 10);
                    if (number_end != field && id >= 0 && id <= 0x7fffffffL) {
                        field = number_end;
                        while (*field == ' ' || *field == '\t')
                            ++field;
                        if (*field == ',') {
                            ++field;
                            while (*field == ' ' || *field == '\t')
                                ++field;
                            if (*field == '"')
                                ++field;
                            path_start = field;
                            path_end = path_start;
                            while (*path_end != 0 && *path_end != '"' &&
                                   *path_end != '\r')
                                ++path_end;
                            saved = *path_end;
                            *path_end = 0;
                            if (*path_start != 0 &&
                                kinoko_se_load_entry((int)id, path_start))
                                ++loaded;
                            *path_end = saved;
                        }
                    }
                }
                if (line_end == end)
                    break;
                cursor = line_end + 1;
            }
        }
        kinoko_trace_i32("loadse:entries-loaded", loaded);
    } else {
        kinoko_trace("loadse:blob-read-failed");
    }
    free(blob);
    kinoko_reader_close(reader);
}

int32_t kinoko_audio_load_sound_table(const char* path) {
    /* LoadSE builds the same ID -> CDSBuffer table that PlaySE consumes. */
    kinoko_loadse_blob(path);
    return 0;
}

namespace {
// Constructed last and destroyed first: workers cannot race member destruction.
struct AudioRuntimeShutdown {
    ~AudioRuntimeShutdown() {
        kinoko_audio_shutdown_resources();
    }
} audio_runtime_shutdown;
}
