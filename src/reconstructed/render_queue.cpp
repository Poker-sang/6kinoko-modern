#include "kinoko/render_queue.h"
#include "kinoko/method_entry.hpp"
#include <list>
#include <new>

namespace {
// 46A210 appends every borrowed layer; duplicates and insertion order matter.
std::list<KinokoRenderLayer*> layers;
uint64_t clear_count = 0;
using DrawLayer = decltype(KinokoRenderLayerMethods::update);
}
extern "C" void kinoko_initialize_render_queue(void) { kinoko_clear_render_queue(); }
extern "C" void* kinoko_render_queue_identity(void) { return &layers; }
extern "C" void* kinoko_render_queue_first(void) {
    return layers.empty() ? static_cast<void*>(&layers) : &layers.front();
}
extern "C" int32_t kinoko_render_queue_size(void) { return static_cast<int32_t>(layers.size()); }
extern "C" void* kinoko_clear_render_queue(void) {
    layers.clear();
    ++clear_count;
    return &layers;
}
extern "C" void *kinoko_render_queue_append(KinokoRenderLayer *object) {
    if (layers.size() == layers.max_size()) return nullptr;
    try {
        return &layers.emplace_back(object);
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}
extern "C" void kinoko_draw_render_queue(KinokoCamera* camera) {
    const auto initial_clear_count = clear_count;
    for (auto* object : layers) {
        if (auto draw = kinoko::method::entry<DrawLayer>(object, 0))
            draw(object, nullptr, camera);
        // A callback may replace the queue, invalidating even the current node.
        if (clear_count != initial_clear_count) break;
    }
}
