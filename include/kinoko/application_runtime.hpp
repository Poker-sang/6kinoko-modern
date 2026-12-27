#include "kinoko/compiler_compat.h"
#pragma once
#include "kinoko/runtime_sync.hpp"
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace kinoko::application {
struct Scene;
struct Manager;
struct Transition;
struct SceneMethods {
    void* (__fastcall *destroy)(Scene*, void*, unsigned);
    int32_t (__fastcall *update)(Scene*, void*);
    int32_t (__fastcall *draw)(Scene*, void*);
    void *reserved;
    int32_t (__fastcall *enter)(Scene*, void*, int32_t);
    int32_t (__fastcall *leave)(Scene*, void*, int32_t);
};
struct Scene { const SceneMethods *methods; };
struct ManagerMethods {
    int32_t (__fastcall *initialize)(Manager*, void*);
    int32_t (__fastcall *shutdown)(Manager*, void*);
    int32_t (__fastcall *update)(Manager*, void*);
    int32_t (__fastcall *draw)(Manager*, void*);
    Scene* (__fastcall *create_scene)(Manager*, void*, int32_t);
};
struct Manager { const ManagerMethods *methods; };
struct TransitionMethods {
    int32_t (__fastcall *initialize)(Transition*, void*);
    int32_t (__fastcall *shutdown)(Transition*, void*);
    int32_t (__fastcall *update)(Transition*, void*);
    uint8_t (__fastcall *ready)(Transition*, void*);
    int32_t (__fastcall *draw)(Transition*, void*);
};
struct Transition { const TransitionMethods *methods; };
// Native host configuration; no disk or original-memory overlay.
struct Configuration {
    int32_t width = 0, height = 0;
    Manager *manager = nullptr;
    int32_t initial_scene = 0;
    Transition *transition = nullptr;
    uint8_t graphics = 1, input = 1, audio = 1;
    uint8_t show_cursor = 1, separate_draw = 0, show_fps = 0, archives = 1;
};
static_assert(offsetof(Configuration, archives) == offsetof(Configuration, graphics) + 6);
static_assert(offsetof(SceneMethods, enter) == 4*sizeof(void*));
static_assert(offsetof(ManagerMethods, create_scene) == 4*sizeof(void*));

// Native owner, no longer overlaid on the split RetDec globals or byte block.
struct State {
    Configuration config;
    kinoko::runtime::Thread game_thread, display_thread, retire_thread, load_thread;
    kinoko::runtime::EventOwner display_event, retire_event;
    std::recursive_mutex scene_lock;
    std::atomic<bool> running{false}, scene_load_failed{false};
    Scene *scene = nullptr, *pending_scene = nullptr;
    int32_t requested_scene = 0, current_scene = -1;
    std::atomic<uint32_t> frame_count{0}, draw_count{0}, present_count{0};
    uint32_t statistics_time = 0;
    bool timer_period = false, input_initialized = false, audio_initialized = false;
    bool graphics_initialized = false, renderer_initialized = false;
    bool manager_started = false, transition_started = false;
    bool constructed = false;
    State() = default;
    bool is_running() const noexcept { return running.load(); }
    void fail_scene_load() noexcept {
        scene_load_failed.store(true);
        running.store(false);
    }
    State(const State&) = delete;
    State& operator=(const State&) = delete;
};
extern State state;
void activate_pending_scene();
bool initialize_input_audio(const Configuration& configuration);
bool initialize_components();
void update_frame();
bool draw_frame();
}
