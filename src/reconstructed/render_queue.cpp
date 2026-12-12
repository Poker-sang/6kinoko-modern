#include "kinoko/render_queue.h"
#include "kinoko/method_entry.hpp"
#include <list>
#include <new>

namespace {
// 46A210 appends every borrowed layer; duplicates and insertion order matter.
std::list<KinokoRenderLayer*> layers;
using DrawLayer = decltype(KinokoRenderLayerMethods::update);
}
extern "C" void kinoko_initialize_render_queue(void) { layers.clear(); }
extern "C" void* kinoko_render_queue_identity(void) { return &layers; }
extern "C" void* kinoko_render_queue_first(void) {
    return layers.empty() ? static_cast<void*>(&layers) : &layers.front();
}
extern "C" int32_t kinoko_render_queue_size(void) { return static_cast<int32_t>(layers.size()); }
extern "C" void* kinoko_clear_render_queue(void) {
    layers.clear();
    return &layers;
}
extern "C" void *kinoko_render_queue_append(KinokoRenderLayer *object) {
    try {
        return &layers.emplace_back(object);
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}
extern "C" void kinoko_draw_render_queue(KinokoCamera* camera) {
    for (auto* object : layers) {
        if (auto draw = kinoko::method::entry<DrawLayer>(object, 0))
            draw(object, nullptr, camera);
    }
}
