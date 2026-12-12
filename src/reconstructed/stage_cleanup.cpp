#include "kinoko/act_ownership.hpp"
#include "kinoko/integer_map.h"
#include "kinoko/render_queue.h"
#include "kinoko/stage_cleanup.h"
#include "kinoko/stage_records.hpp"
#include "kinoko/actor_cleanup.h"
#include "kinoko/act_resource_records.hpp"
#include "kinoko/act_resource.h"
#include <cstddef>
#include <cstdlib>
#include <climits>
#include <iterator>
#include <list>
#include <new>
#include <utility>
#include "kinoko/memory_access.hpp"
#include "kinoko/script_diagnostics.hpp"

extern "C" {
extern void* kinoko_stage_list_slot;
extern int32_t kinoko_stage_count;
extern KinokoIntegerMap* kinoko_sound_lookup;
extern int32_t kinoko_sound_lookup_count;
int32_t kinoko_audio_shutdown_resources(void);
}

struct KinokoStageNode {
    KinokoStageOwner* owner;
    std::list<KinokoStageNode>::iterator position;
};

namespace {
using namespace kinoko::stage;

struct StageList {
    std::list<KinokoStageNode> entries;
    bool clearing = false;
};
uint64_t revision = 0;
StageList* stages() { return static_cast<StageList*>(kinoko_stage_list_slot); }
void release_stage_list() {
    ++revision;
    delete stages();
    kinoko_stage_list_slot = nullptr;
    kinoko_stage_count = 0;
}
void release_render_queue() { kinoko_clear_render_queue(); }
void release_sound_tree() {
    kinoko_integer_map_destroy(kinoko_sound_lookup);
    kinoko_sound_lookup = nullptr;
    kinoko_sound_lookup_count = 0;
}
}

uint64_t kinoko::stage::list_revision() noexcept { return revision; }

extern "C" void kinoko_stage_owner_destroy(KinokoStageOwner *storage) {
    if (!storage) return;
    const OwnerView owner(storage);
    const auto source = owner.get(&OwnerRecord::document);
    const auto holder = owner.get(&OwnerRecord::holder);
    std::free(holder);
    owner.set(&OwnerRecord::holder, static_cast<KinokoActSourceHolder *>(nullptr));
    if (source) {
        kinoko::act::delete_document(source); // genuine 465FCC virtual dispatch
        owner.set(&OwnerRecord::document, static_cast<KinokoActDocument *>(nullptr));
    }
    // The source destructor is a callback and may update the owner record.
    if (auto* runtime_pointer = owner.get(&OwnerRecord::runtime)) {
        kinoko_act_runtime_dispose(runtime_pointer);
        std::free(runtime_pointer);
    }
    std::free(storage);
}

extern "C" int32_t kinoko_register_stage_list_cleanup() {
    kinoko_stage_list_construct();
    if (!stages()) return -1;
    const int result = std::atexit(release_stage_list);
    if (result) release_stage_list();
    return result;
}

extern "C" int32_t kinoko_register_render_queue_cleanup() {
    kinoko_initialize_render_queue();
    return std::atexit(release_render_queue);
}

extern "C" int32_t kinoko_register_sound_tree_cleanup() {
    kinoko_sound_lookup = kinoko_integer_map_create();
    kinoko_sound_lookup_count = 0;
    if (!kinoko_sound_lookup) return -1;
    const int result = std::atexit(release_sound_tree);
    if (result) release_sound_tree();
    return result;
}

// 465F70: destroy payloads first, reset the list, then release its nodes.
extern "C" int32_t kinoko_clear_global_stages() {
    auto* list = stages();
    if (!list || list->clearing) return kinoko::script::diagnostic_address(list);
    list->clearing = true;
    const auto pass = revision;
    for (auto& entry : list->entries) {
        // The document destructor can re-enter cleanup or replace the list.
        kinoko_stage_owner_destroy(std::exchange(entry.owner, nullptr));
        if (revision != pass) return kinoko::script::diagnostic_address(stages());
    }
    ++revision;
    list->entries.clear();
    list->clearing = false;
    kinoko_stage_count = 0;
    return kinoko::script::diagnostic_address(list);
}

// 470890: the rebuilt sound manager owns buffers in its SE pool and BGM
// track records. Join its workers before releasing that storage; then clear
// the non-owning original ID lookup tree, preserving its sentinel.
extern "C" int32_t kinoko_clear_global_sound() {
    kinoko_audio_shutdown_resources();
    kinoko_integer_map_clear(kinoko_sound_lookup);
    kinoko_sound_lookup_count = 0;
    return 1;
}

extern "C" void kinoko_stage_list_construct() {
    if (stages()) return;
    kinoko_stage_list_slot = kinoko::memory::allocate_container<StageList>();
    kinoko_stage_count = 0;
}
extern "C" void kinoko_stage_list_destroy() { release_stage_list(); }
extern "C" KinokoStageNode *kinoko_stage_list_end() {
    return static_cast<KinokoStageNode*>(kinoko_stage_list_slot);
}
extern "C" KinokoStageNode *kinoko_stage_list_first() {
    auto* list = stages();
    return list && !list->entries.empty() ? &list->entries.front() : kinoko_stage_list_end();
}
extern "C" KinokoStageNode *kinoko_stage_list_next(KinokoStageNode *node) {
    auto position = node->position;
    ++position;
    return position == stages()->entries.end() ? kinoko_stage_list_end() : &*position;
}
extern "C" KinokoStageOwner *kinoko_stage_list_value(const KinokoStageNode *node) {
    return node->owner;
}
extern "C" KinokoStageNode *kinoko_stage_list_append(KinokoStageOwner *owner) {
    auto* list = stages();
    if (!list) return nullptr;
    auto& entries = list->entries;
    if (entries.size() == entries.max_size() || entries.size() >= INT32_MAX) return nullptr;
    try {
        auto& node = entries.emplace_back();
        node.owner = owner;
        node.position = std::prev(entries.end());
        kinoko_stage_count = static_cast<int32_t>(entries.size());
        return &node;
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}

