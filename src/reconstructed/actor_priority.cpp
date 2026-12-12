#include "kinoko/actor_priority.h"
#include "kinoko/actor_records.hpp"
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

Tree* storage(void* index) {
    return static_cast<Tree*>(IndexView(index).get(&TreeIndex::head));
}

// The manager and the replay reader compare the end token with TreeIndex::head.
void* token(Tree& items, Tree::iterator position) {
    if (position == items.end()) return &items;
    return position->second.get();
}
}

extern "C" void kinoko_priority_construct(void* index) {
    Tree* items = nullptr;
    try {
        items = new Tree;
    } catch (const std::bad_alloc&) {
        // An empty index may retry allocation on its first insertion.
    }
    const IndexView view(index);
    view.set(&TreeIndex::head, static_cast<void*>(items));
    view.set(&TreeIndex::count, int32_t{0});
}

extern "C" void kinoko_priority_clear(void* index) {
    if (auto* items = storage(index)) items->clear();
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
        const auto hint = insert_left ? items->lower_bound(key) : items->upper_bound(key);
        const auto position = items->emplace_hint(hint, key, std::move(entry));
        position->second->position = position;
        IndexView(index).set(&TreeIndex::count, static_cast<int32_t>(items->size()));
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
    auto node = items.extract(position);
    node.key() = priority;
    // Even an unchanged priority moves behind its peers. Keep the borrowed
    // entry alive without a fallible allocation between removal and insertion.
    position = items.insert(items.upper_bound(priority), std::move(node));
}

extern "C" void* kinoko_actor_priority_erase_next(void* index, void* entry) {
    auto* items = storage(index);
    if (!items || !entry || entry == items) return nullptr;
    const auto next = items->erase(static_cast<Entry*>(entry)->position);
    IndexView(index).set(&TreeIndex::count, static_cast<int32_t>(items->size()));
    return token(*items, next);
}

extern "C" void kinoko_actor_priority_erase(void* index, void* entry) {
    kinoko_actor_priority_erase_next(index, entry);
}

extern "C" void* kinoko_actor_priority_first(void* index) {
    auto* items = storage(index);
    return items ? token(*items, items->begin()) : nullptr;
}

extern "C" void* kinoko_actor_priority_next(void* index, void* entry) {
    return token(*storage(index), std::next(static_cast<Entry*>(entry)->position));
}

extern "C" KinokoActor* kinoko_actor_priority_value(void* entry) {
    return static_cast<Entry*>(entry)->actor;
}
