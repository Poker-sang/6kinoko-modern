#include "kinoko/timer_events.h"
#include "kinoko/runtime_sync.hpp"
#include "kinoko/runtime_clock.h"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <list>
#include <mutex>
#include <new>
#include <utility>
struct KinokoFrameEvent { kinoko::runtime::EventHandle event; };
namespace {
using namespace kinoko::runtime;
struct FrameTimer {
    std::recursive_mutex lock;
    Thread thread;
    std::atomic<bool> running{false};
    bool initialized = false, period_requested = false;
    std::list<KinokoFrameEvent> events;
};
FrameTimer timer;
auto find_event(const KinokoFrameEvent* token) {
    return std::find_if(timer.events.begin(), timer.events.end(),
        [token](const auto& entry) { return &entry == token; });
}
void timer_worker(void*) {
    while (timer.running.load()) {
        kinoko_clock_delay(16);
        std::lock_guard lock(timer.lock);
        for (const auto& entry : timer.events) signal(entry.event);
    }
}
void shutdown() {
    if (!timer.initialized) return;
    timer.running.store(false);
    timer.thread.reset();
    {
        std::lock_guard lock(timer.lock);
        for (const auto& entry : timer.events) close_event(entry.event);
        timer.events.clear();
    }
    if (timer.period_requested) kinoko_clock_release_resolution();
    timer.initialized = timer.period_requested = false;
}
}
extern "C" void kinoko_frame_timer_initialize() noexcept(false) {
    if (timer.initialized) return;
    if (std::atexit(shutdown) != 0) throw std::bad_alloc();
    timer.initialized = true;
    timer.period_requested = kinoko_clock_request_resolution() != 0;
    timer.running.store(true);
    if (!timer.thread.start(timer_worker, nullptr, Priority::time_critical)) timer.running.store(false);
}
extern "C" KinokoFrameEvent* kinoko_frame_timer_register() {
    if (!timer.initialized || !timer.thread) return nullptr;
    auto event = make_event();
    if (!event) return nullptr;
    std::lock_guard lock(timer.lock);
    if (timer.events.size() == timer.events.max_size()) return nullptr;
    try {
        return &timer.events.emplace_back(KinokoFrameEvent{std::move(event)});
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}
extern "C" int32_t kinoko_frame_timer_unregister(KinokoFrameEvent* token) {
    if (!timer.initialized) return 0;
    std::lock_guard lock(timer.lock);
    const auto found = find_event(token);
    if (found == timer.events.end()) return 0;
    close_event(found->event);
    timer.events.erase(found);
    return 1;
}
extern "C" void kinoko_frame_timer_wait(KinokoFrameEvent* token) {
    // Preserve the original skip-on-busy registry rule. A copied shared event
    // keeps a concurrent unregister safe and wakes this waiter on closure.
    if (!timer.initialized) return;
    EventHandle event;
    {
        std::unique_lock lock(timer.lock, std::try_to_lock);
        if (!lock) return;
        const auto found = find_event(token);
        if (found == timer.events.end()) return;
        event = found->event;
    }
    wait(event);
}
