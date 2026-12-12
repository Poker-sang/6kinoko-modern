#include "kinoko/map_manager_records.hpp"
#include "kinoko/map_containers.h"
#include "kinoko/map_layout_records.hpp"
#include "kinoko/act_document_records.hpp"
#include "kinoko/act_resource.h"
#include "kinoko/stage_records.hpp"
#include "allocation_failure.hpp"
#include <cstdlib>
#include <cstring>
#include <vector>
#include <utility>
#include <cstdio>
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #x); std::abort(); } } while (0)
using namespace kinoko::map;
using kinoko::test::allocations_before_failure;
namespace {
std::vector<int> calls;
KinokoMapManager *active;
KinokoActRuntime *expected_player;
KinokoRenderLayer* expected_layer;
ManagerRecord alternate{};
int assignments;
void* __fastcall delete_document(KinokoActDocument *source, void *, unsigned char flags) {
    CHECK(flags == 1);
    CHECK(!ManagerView(active).get(&ManagerRecord::player));
    CHECK(!ManagerView(active).get(&ManagerRecord::source_holder));
    calls.push_back(4); std::free(source); return nullptr;
}
}
extern "C" {
KinokoRenderLayerMethods kinoko_map_render_layer_methods_storage{};
void kinoko_trace(const char *) {}
void kinoko_trace_i32(const char *, int32_t) {}
void* kinoko_sqplus_object_initialize(void* object) { calls.push_back(0); return object; }
void* kinoko_sqplus_object_reset(void* object) { calls.push_back(1); return object; }
void* kinoko_sqplus_object_assign(void* object, const void*) { ++assignments; return object; }
void kinoko_act_runtime_dispose(KinokoActRuntime *player) {
    CHECK(player == expected_player);
    CHECK(kinoko_map_render_at(active, 0) == expected_layer);
    CHECK(kinoko_map_event_count(active) == (expected_layer ? 1u : 0u));
    if (alternate.containers) {
        const ManagerView manager(active);
        auto* current = manager.get(&ManagerRecord::containers);
        manager.set(&ManagerRecord::containers, std::exchange(alternate.containers, current));
    }
    calls.push_back(2);
    // Original deletes the saved runtime, not this callback's replacement.
    ManagerView(active).set(&ManagerRecord::player, reinterpret_cast<KinokoActRuntime *>(1));
}
int32_t __fastcall kinoko_act_increment_frame(KinokoActRuntime *player, void *) {
    CHECK(player == expected_player); calls.push_back(5); return 0;
}
int32_t kinoko_act_update_frame(KinokoActRuntime* player) {
    CHECK(player == expected_player); calls.push_back(6); return 17;
}
}
int main() {
    calls.reserve(16);
    struct Storage { ManagerRecord manager; unsigned char tail[32]; } bytes{};
    std::memset(bytes.tail, 0x6d, sizeof(bytes.tail));
    active = reinterpret_cast<KinokoMapManager *>(&bytes.manager);
    bytes.manager.width = 777;
    bytes.manager.source_act = reinterpret_cast<KinokoActDocument*>(&bytes);
    bytes.manager.source_holder = reinterpret_cast<KinokoActSourceHolder*>(&bytes);
    allocations_before_failure = 0;
    CHECK(!kinoko_map_manager_construct(active));
    CHECK(!bytes.manager.source_act && !bytes.manager.source_holder && !bytes.manager.containers);
    CHECK(!kinoko_map_append_event(active, nullptr) && !kinoko_map_append_render(active, nullptr));
    kinoko_map_manager_clear(active);
    calls.clear();
    CHECK(kinoko_map_manager_construct(active) == active);
    CHECK(bytes.manager.width == 777);
    for (auto byte : bytes.tail) CHECK(byte == 0x6d); // No old 512-byte memset.
    CHECK(kinoko_map_manager_update(active) == 0);
    CHECK(calls == std::vector<int>{0});
    kinoko::stage::DocumentVirtuals methods{};
    methods.deleting_destructor = delete_document;
    auto *document = static_cast<kinoko::act::DocumentRecord *>(std::calloc(1, sizeof(kinoko::act::DocumentRecord)));
    document->vtable = &methods;
    bytes.manager.source_act = reinterpret_cast<KinokoActDocument *>(document);
    bytes.manager.source_holder = static_cast<KinokoActSourceHolder *>(std::malloc(4));
    expected_player = static_cast<KinokoActRuntime *>(std::malloc(192));
    bytes.manager.player = expected_player;
    CHECK(kinoko_map_manager_update(active) == 17);
    CHECK((calls == std::vector<int>{0,5,6}));
    kinoko::camera::Record camera{};
    camera.x = 100; camera.y = 200; camera.center_x = 98.75f; camera.center_y = 203.5f;
    CHECK(kinoko_map_manager_prepare(active, reinterpret_cast<KinokoCamera *>(&camera)) == bytes.manager.source_act);
    CHECK(document->offset_x == -2 && document->offset_y == 3);
    allocations_before_failure = 0;
    CHECK(!kinoko_map_append_render(active, nullptr) && !kinoko_map_render_count(active));
    allocations_before_failure = 0;
    CHECK(!kinoko_map_append_event(active, nullptr) && !kinoko_map_event_count(active));
    CHECK(kinoko_map_append_render(active, nullptr));
    CHECK(kinoko_map_append_event(active, nullptr));
    CHECK(kinoko_map_append_event(active, nullptr));
    const auto capacity = kinoko_map_event_capacity(active);
    kinoko_map_manager_clear(active);
    CHECK((calls == std::vector<int>{0,5,6,1,2,4}));
    CHECK(!bytes.manager.player && !bytes.manager.source_holder && !bytes.manager.source_act);
    CHECK(bytes.manager.width == 777 && kinoko_map_event_capacity(active) == capacity);
    CHECK(kinoko_map_manager_update(active) == 0);
    kinoko_map_manager_clear(active);
    CHECK(calls.back() == 1);
    // Self-transfer must neither destroy nor lose the runtime.
    bytes.manager.player = expected_player = static_cast<KinokoActRuntime *>(std::malloc(192));
    expected_layer = kinoko_map_append_render(active, nullptr);
    CHECK(expected_layer && kinoko_map_append_event(active, nullptr));
    const auto count = calls.size();
    allocations_before_failure = 0;
    CHECK(kinoko_map_manager_assign(active, active) == active);
    CHECK(allocations_before_failure == 0 && kinoko_map_render_at(active, 0) == expected_layer);
    allocations_before_failure = -1;
    CHECK(assignments == 1 && bytes.manager.player == expected_player && calls.size() == count);
    // Distinct-source auto_ptr transfer disposes the OLD destination first.
    ManagerRecord source{};
    auto* source_receiver = reinterpret_cast<KinokoMapManager*>(&source);
    kinoko_map_containers_construct(source_receiver);
    source.player = static_cast<KinokoActRuntime*>(std::malloc(192));
    auto* transferred = source.player;
    source.width = 901;
    LayoutRecord layout{};
    auto* borrowed = reinterpret_cast<KinokoActLayout*>(&layout);
    CHECK(kinoko_map_append_event(source_receiver, borrowed));
    auto* original = kinoko_map_append_render(source_receiver, borrowed);
    CHECK(original && kinoko_map_append_render(source_receiver, nullptr));
    auto* replacement = reinterpret_cast<KinokoMapManager*>(&alternate);
    kinoko_map_containers_construct(replacement);
    CHECK(kinoko_map_append_event(replacement, nullptr) && kinoko_map_append_event(replacement, nullptr));
    kinoko_map_containers_clear(replacement);
    auto* installed = alternate.containers;
    kinoko::native::RecordView<RenderLayerRecord>(original).set(&RenderLayerRecord::methods, static_cast<const void*>(nullptr));
    // Fail each allocation in turn, including list sentinels where present.
    int failures = 0;
    for (;;) {
        allocations_before_failure = failures;
        auto* result = kinoko_map_manager_assign(active, source_receiver);
        const bool injected = allocations_before_failure < 0;
        allocations_before_failure = -1;
        if (result) {
            CHECK(result == active && !injected && failures > 0);
            break;
        }
        CHECK(injected && assignments == 1 && calls.size() == count);
        CHECK(source.player == transferred && bytes.manager.player == expected_player);
        CHECK(bytes.manager.width == 777 && kinoko_map_render_at(active, 0) == expected_layer);
        CHECK(kinoko_map_render_at(source_receiver, 0) == original && kinoko_map_render_count(source_receiver) == 2);
        CHECK(kinoko_map_event_count(active) == 1 && !kinoko_map_event_at(active, 0));
        CHECK(kinoko_map_event_at(source_receiver, 0) == borrowed);
        ++failures;
    }
    CHECK(!source.player && bytes.manager.player == transferred);
    CHECK(assignments == 2 && calls.size() == count + 1 && calls.back() == 2);
    CHECK(bytes.manager.containers == installed && kinoko_map_render_at(replacement, 0) == expected_layer);
    CHECK(kinoko_map_event_count(replacement) == 1 && !kinoko_map_event_at(replacement, 0));
    CHECK(bytes.manager.width == 901 && kinoko_map_event_at(active, 0) == borrowed);
    CHECK(kinoko_map_event_capacity(active) == capacity && kinoko_map_render_count(active) == 2);
    auto* copy = kinoko_map_render_at(active, 0);
    CHECK(copy && copy != original);
    const auto layer = kinoko::native::RecordView<RenderLayerRecord>(copy).load();
    CHECK(layer.methods == &kinoko_map_render_layer_methods_storage && layer.layout == borrowed);
    kinoko_map_containers_destroy(source_receiver);
    kinoko_map_containers_destroy(replacement);
    std::free(transferred); bytes.manager.player = nullptr;
    kinoko_map_containers_destroy(active);
    return 0;
}
