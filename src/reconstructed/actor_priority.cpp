#include "kinoko/actor_priority.h"
#include "kinoko/actor_records.hpp"
#include "kinoko/memory_access.hpp"
#include <iterator>
#include <map>
#include <memory>
#include <new>
#include <utility>

namespace {
using namespace kinoko::actor;
using IndexView = kinoko::native::RecordView<TreeIndex>;
struct Entry;
using Tree = std::multimap<int32_t, std::unique_ptr<Entry>>;
struct Entry {
    KinokoActor* actor;
    Tree::iterator position;
};

struct PriorityStorage {
    Tree entries;
    uint64_t revision = 0;
};

PriorityStorage* storage(void* index) {
    return static_cast<PriorityStorage*>(IndexView(index).get(&TreeIndex::head));
}

// The manager and the replay reader compare the end token with TreeIndex::head.
void* token(PriorityStorage& items, Tree::iterator position) {
    if (position == items.entries.end()) return &items;
    return position->second.get();
}
}

uint64_t kinoko::actor::priority_revision(void* index) noexcept {
    const auto* items = storage(index);
    return items ? items->revision : 0;
}

extern "C" void kinoko_priority_construct(void* index) {
    // A standalone empty index may retry allocation on its first insertion.
    auto* items = kinoko::memory::allocate_container<PriorityStorage>();
    const IndexView view(index);
    view.set(&TreeIndex::head, static_cast<void*>(items));
    view.set(&TreeIndex::count, int32_t{0});
}

extern "C" void kinoko_priority_clear(void* index) {
    if (auto* items = storage(index)) {
        items->entries.clear();
        ++items->revision;
    }
    IndexView(index).set(&TreeIndex::count, int32_t{0});
}

extern "C" void kinoko_priority_destroy(void* index) {
    delete storage(index);
    const IndexView view(index);
    view.set(&TreeIndex::head, static_cast<void*>(nullptr));
    view.set(&TreeIndex::count, int32_t{0});
}

extern "C" void* kinoko_actor_priority_insert_ordered(void* index, KinokoActor* actor, int32_t insert_left) {
    if (!storage(index)) kinoko_priority_construct(index);
    auto* items = storage(index);
    if (!items) return nullptr;
    try {
        auto entry = std::make_unique<Entry>();
        entry->actor = actor;
        const auto key = actor ? ActorView(actor).get(&ActorRecord::priority) : 0;
        auto& entries = items->entries;
        const auto hint = insert_left ? entries.lower_bound(key) : entries.upper_bound(key);
        const auto position = entries.emplace_hint(hint, key, std::move(entry));
        position->second->position = position;
        ++items->revision;
        IndexView(index).set(&TreeIndex::count, static_cast<int32_t>(entries.size()));
        return position->second.get();
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}

extern "C" void* kinoko_actor_priority_insert(void* index, KinokoActor* actor) {
    return kinoko_actor_priority_insert_ordered(index, actor, 0);
}

extern "C" void kinoko_actor_priority_reindex(void* index, void* entry, int32_t priority) {
    auto& items = *storage(index);
    auto& position = static_cast<Entry*>(entry)->position;
    auto node = items.entries.extract(position);
    node.key() = priority;
    // Even an unchanged priority moves behind its peers. Keep the borrowed
    // entry alive without a fallible allocation between removal and insertion.
    position = items.entries.insert(items.entries.upper_bound(priority), std::move(node));
    ++items.revision;
}

extern "C" void* kinoko_actor_priority_erase_next(void* index, void* entry) {
    auto* items = storage(index);
    if (!items || !entry || entry == items) return nullptr;
    const auto next = items->entries.erase(static_cast<Entry*>(entry)->position);
    ++items->revision;
    IndexView(index).set(&TreeIndex::count, static_cast<int32_t>(items->entries.size()));
    return token(*items, next);
}

extern "C" void kinoko_actor_priority_erase(void* index, void* entry) {
    kinoko_actor_priority_erase_next(index, entry);
}

extern "C" void* kinoko_actor_priority_first(void* index) {
    auto* items = storage(index);
    return items ? token(*items, items->entries.begin()) : nullptr;
}

extern "C" void* kinoko_actor_priority_next(void* index, void* entry) {
    return token(*storage(index), std::next(static_cast<Entry*>(entry)->position));
}

extern "C" KinokoActor* kinoko_actor_priority_value(void* entry) {
    return static_cast<Entry*>(entry)->actor;
}
