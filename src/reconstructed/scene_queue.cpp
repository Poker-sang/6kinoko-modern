#include "kinoko/scene_queue.h"
#include "kinoko/application_runtime.hpp"
#include <list>
#include <memory>
#include <mutex>
#include <new>
#include <utility>

namespace kinoko::application {
namespace {
struct DestroyScene {
    void operator()(Scene* scene) const { scene->methods->destroy(scene, nullptr, 1); }
};
using RetiredScene = std::unique_ptr<Scene, DestroyScene>;
std::list<RetiredScene> retired_scenes;
}
void activate_pending_scene() {
    RetiredScene previous;
    {
        std::lock_guard lock(state.scene_lock);
        if (!state.pending_scene) return;
        previous.reset(state.scene);
        state.scene = std::exchange(state.pending_scene, nullptr);
    }
    if (previous) {
        previous->methods->leave(previous.get(), nullptr, state.requested_scene);
        try {
            std::lock_guard lock(state.scene_lock);
            if (retired_scenes.size() < retired_scenes.max_size())
                retired_scenes.push_back(std::move(previous));
        } catch (const std::bad_alloc&) {
            // The local owner still holds the old scene. Release it outside the lock.
        }
        if (previous) previous.reset();
        else if (state.retire_event) kinoko::runtime::signal(state.retire_event.get());
    }
    if (state.scene) state.scene->methods->enter(state.scene, nullptr, state.current_scene);
    state.current_scene = state.requested_scene;
}
}
extern "C" void kinoko_initialize_scene_queue() {
    kinoko_destroy_retired_scenes();
}
extern "C" void kinoko_destroy_retired_scenes() {
    using namespace kinoko::application;
    for (;;) {
        RetiredScene object;
        {
            std::lock_guard lock(state.scene_lock);
            if (retired_scenes.empty()) return;
            // A deleting destructor can re-enter this drain.
            object = std::move(retired_scenes.front());
            retired_scenes.pop_front();
        }
    }
}
