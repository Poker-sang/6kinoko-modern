bool kinoko_replay_start(){return true;}
bool kinoko_replay_finish(bool game_started){return game_started;}
#include "kinoko/critical_section.h"
#include "kinoko/game_runtime.h"
#include "kinoko/input_service.h"
#include "kinoko/timer_events.h"
#include "kinoko/application.h"
#include "kinoko/application_runtime.hpp"
#include "kinoko/renderer.h"
#include "kinoko/scene_queue.h"
#include "kinoko/render_target.h"
#include "kinoko/game_math.h"
#include "allocation_failure.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <utility>
#include <vector>

namespace {
std::vector<int> device_calls;
int input_result=1, keyboard_result=1, controllers_result=1, mouse_result=1, audio_result=1;
int graphics_result=0, renderer_result=0, manager_result=0;
enum Step {
    start_manager, start_transition, stop_manager, stop_transition,
    stop_audio, stop_input, reset_renderer, release_graphics
};
std::vector<Step> lifecycle;
}
namespace kinoko::graphics { void stop() {} }
extern "C" {
KinokoRenderer kinoko_renderer{};
KinokoCriticalSection kinoko_graphics_lock{};
KinokoGraphics kinoko_graphics{};
char kinoko_packed_assets = 0;
// Isolated host/device ports. No game startup, timer or device is invoked by
// this contract; only the callback/state functions below are under examination.
void kinoko_trace(const char*) {}
int32_t kinoko_application_initialize_host() { return 1; }
const char* kinoko_application_open_archives() { return nullptr; }
void kinoko_application_set_archive_mode(int32_t enabled) { kinoko_packed_assets = enabled != 0; }
const char* kinoko_application_title() { return "fixture"; }
const char* kinoko_application_error() { return "fixture"; }
void kinoko_seed_random(uint32_t) {}
int32_t kinoko_audio_initialize_device() { device_calls.push_back(5); return audio_result; }
int32_t kinoko_audio_shutdown_device() { lifecycle.push_back(stop_audio); return 0; }
int32_t kinoko_graphics_create(int32_t, int32_t) { return graphics_result; }
int32_t kinoko_graphics_release() { lifecycle.push_back(release_graphics); return 0; }
int32_t kinoko_graphics_toggle_window() { return 0; }
kinoko::graphics::Result kinoko_graphics_poll() { return kinoko::graphics::ok; }
int32_t kinoko_graphics_present() { return 0; }
int32_t kinoko_renderer_initialize() { return renderer_result; }
int32_t kinoko_renderer_before_reset(KinokoRenderer*) { lifecycle.push_back(reset_renderer); return 0; }
void kinoko_remove_device_listener(KinokoDeviceListener*) {}
unsigned long kinoko_run_game_math(unsigned long (__stdcall *)(void*), void*) noexcept(false) { return 0; }
int32_t kinoko_input_initialize() { device_calls.push_back(1); return input_result; }
int32_t kinoko_input_shutdown() { lifecycle.push_back(stop_input); return 0; }
int32_t kinoko_input_open_keyboard() { device_calls.push_back(2); return keyboard_result; }
int32_t kinoko_input_open_controllers() { device_calls.push_back(3); return controllers_result; }
int32_t kinoko_input_open_mouse() { device_calls.push_back(4); return mouse_result; }
int32_t kinoko_input_poll() { return 0; }
KinokoFrameEvent* kinoko_frame_timer_register() { return nullptr; }
void kinoko_frame_timer_wait(KinokoFrameEvent*) {}
int32_t kinoko_frame_timer_unregister(KinokoFrameEvent*) { return 0; }
}
namespace {
using namespace kinoko::application;
std::vector<int> calls;
int32_t next_scene = 7;
bool drain_on_destroy = false;
bool throw_on_load = false;
int32_t __fastcall manager_initialize(Manager*, void*) { lifecycle.push_back(start_manager); return manager_result; }
int32_t __fastcall manager_shutdown(Manager*, void*) { lifecycle.push_back(stop_manager); return 0; }
int32_t __fastcall transition_initialize(Transition*, void*) { lifecycle.push_back(start_transition); return 1; }
int32_t __fastcall transition_shutdown(Transition*, void*) { lifecycle.push_back(stop_transition); return 0; }
Scene* __fastcall failed_scene(Manager*, void*, int32_t) {
    if (throw_on_load) throw std::bad_alloc();
    return nullptr;
}
int32_t __fastcall manager_update(Manager*, void*) { calls.push_back(1); return 0; }
int32_t __fastcall transition_update(Transition*, void*) { calls.push_back(2); return 0; }
int32_t __fastcall scene_update(Scene*, void*) { calls.push_back(3); return next_scene; }
int32_t __fastcall scene_draw(Scene*, void*) { calls.push_back(4); return 0; }
int32_t __fastcall manager_draw(Manager*, void*) { calls.push_back(5); return 1; }
int32_t __fastcall transition_draw(Transition*, void*) { calls.push_back(6); return 1; }
int32_t __fastcall scene_leave(Scene*, void*, int32_t id) { calls.push_back(100 + id); return 0; }
int32_t __fastcall scene_enter(Scene*, void*, int32_t id) { calls.push_back(200 + id); return 0; }
void* __fastcall scene_destroy(Scene* scene, void*, unsigned flags) {
    calls.push_back(300 + flags);
    if (std::exchange(drain_on_destroy, false)) kinoko_destroy_retired_scenes();
    return scene;
}
#define CHECK(value) do { if (!(value)) { std::fprintf(stderr, "application line %d: %s\n", __LINE__, #value); return 1; } } while (0)
}
int main() {
    using namespace kinoko::application;
    kinoko_graphics_lock.native = new std::recursive_mutex;
    Configuration devices;
    for (int failure=1; failure<=5; ++failure) {
        input_result=keyboard_result=controllers_result=mouse_result=audio_result=1;
        int* results[]={&input_result,&keyboard_result,&controllers_result,&mouse_result,&audio_result};
        *results[failure-1]=0; device_calls.clear();
        CHECK(initialize_input_audio(devices)==(failure==4));
        const int last=failure==4 ? 5 : failure;
        std::vector<int> expected;
        for(int i=1;i<=last;++i) expected.push_back(i);
        CHECK(device_calls==expected && state.input_initialized==(failure!=1));
        CHECK(state.audio_initialized == (failure == 4));
        kinoko_application_shutdown();
        CHECK(!state.input_initialized && !state.audio_initialized);
    }
    input_result=0x100; device_calls.clear();
    CHECK(!initialize_input_audio(devices) && device_calls==std::vector<int>{1});
    devices.input=devices.audio=0; device_calls.clear();
    CHECK(initialize_input_audio(devices) && device_calls.empty());
    lifecycle.clear();
    kinoko_application_shutdown();
    CHECK(lifecycle.empty());
    devices.audio=1; audio_result=1;
    CHECK(initialize_input_audio(devices) && device_calls==std::vector<int>{5});
    kinoko_application_shutdown();
    CHECK(lifecycle == std::vector<Step>{stop_audio});
    ManagerMethods manager_methods{};
    manager_methods.initialize = manager_initialize;
    manager_methods.shutdown = manager_shutdown;
    manager_methods.update = manager_update;
    manager_methods.draw = manager_draw;
    manager_methods.create_scene = failed_scene;
    TransitionMethods transition_methods{};
    transition_methods.initialize = transition_initialize;
    transition_methods.shutdown = transition_shutdown;
    transition_methods.update = transition_update;
    transition_methods.draw = transition_draw;
    // Both callback objects are owned before device startup. Stop only the
    // callbacks entered, even if initialization or first scene creation fails.
    auto failed_startup = [&](const std::vector<Step>& expected) {
        lifecycle.clear();
        state.config = {};
        state.config.manager = static_cast<Manager*>(std::malloc(sizeof(Manager)));
        state.config.transition = static_cast<Transition*>(std::malloc(sizeof(Transition)));
        CHECK(state.config.manager && state.config.transition);
        state.config.manager->methods = &manager_methods;
        state.config.transition->methods = &transition_methods;
        CHECK(!initialize_components());
        kinoko_application_shutdown();
        CHECK(!state.config.manager && !state.config.transition);
        CHECK(!state.manager_started && !state.transition_started);
        CHECK(!state.input_initialized && !state.audio_initialized);
        CHECK(!state.graphics_initialized && !state.renderer_initialized);
        kinoko_application_shutdown();
        CHECK(lifecycle == expected);
        return 0;
    };
    CHECK(failed_startup({}) == 0);
    graphics_result = 1;
    CHECK(failed_startup({release_graphics}) == 0);
    renderer_result = 1;
    input_result = 0;
    CHECK(failed_startup({reset_renderer, release_graphics}) == 0);
    input_result = 1;
    audio_result = 0x100;
    CHECK(failed_startup({stop_input, reset_renderer, release_graphics}) == 0);
    audio_result = 1;
    CHECK(failed_startup({start_manager, stop_manager, stop_audio, stop_input, reset_renderer, release_graphics}) == 0);
    manager_result = 1;
    CHECK(failed_startup({start_manager, start_transition, stop_manager, stop_transition,
                          stop_audio, stop_input, reset_renderer, release_graphics}) == 0);
    SceneMethods scene_methods{};
    scene_methods.update = scene_update;
    scene_methods.draw = scene_draw;
    scene_methods.enter = scene_enter;
    scene_methods.leave = scene_leave;
    scene_methods.destroy = scene_destroy;
    Manager manager{&manager_methods};
    Transition transition{&transition_methods};
    Scene first{&scene_methods}, second{&scene_methods};
    state.config.input = 0;
    state.config.manager = &manager; state.config.transition = &transition;
    state.current_scene = state.requested_scene = 7; state.scene = &first;
    state.running.store(true);
    update_frame();
    CHECK((calls == std::vector<int>{1, 2, 3}));
    CHECK(state.frame_count == 1 && state.requested_scene == 7);
    calls.clear();
    CHECK(!draw_frame());
    CHECK((calls == std::vector<int>{4, 5, 6})); // No short-circuiting callbacks.
    CHECK(!kinoko_renderer.present_pending);
    calls.clear();
    state.pending_scene = &second; state.requested_scene = 9;
    activate_pending_scene();
    CHECK((calls == std::vector<int>{109, 207}));
    CHECK(state.scene == &second && !state.pending_scene && state.current_scene == 9);
    drain_on_destroy = true;
    kinoko_destroy_retired_scenes();
    CHECK((calls == std::vector<int>{109, 207, 301}));
    calls.clear();
    calls.reserve(8);
    state.pending_scene = &first;
    state.requested_scene = 10;
    kinoko::test::allocations_before_failure = 0;
    activate_pending_scene();
    CHECK(kinoko::test::allocations_before_failure == -1);
    kinoko_destroy_retired_scenes();
    CHECK((calls == std::vector<int>{110, 301, 209}));
    CHECK(state.scene == &first && !state.pending_scene && state.current_scene == 10);
    next_scene = -1;
    update_frame();
    CHECK(!state.is_running() && state.requested_scene == -1 && state.frame_count == 1);
    CHECK(!state.scene_load_failed);
    for (bool fail_allocation : {false, true}) {
        state.requested_scene = state.current_scene;
        state.scene_load_failed.store(false);
        state.running.store(true);
        next_scene = 11;
        throw_on_load = fail_allocation;
        update_frame();
        CHECK(state.load_thread);
        state.load_thread.reset();
        CHECK(!state.is_running() && state.scene_load_failed && !state.pending_scene);
        CHECK(state.scene == &first && state.current_scene == 10);
    }
    state.scene = nullptr; state.config.manager = nullptr; state.config.transition = nullptr;
    delete kinoko_graphics_lock.native;
    std::puts("PASS: typed application callbacks, transition IDs, deferred destruction and scene exit");
}

namespace kinoko::game { application::Manager *create_manager() { return nullptr; } }
