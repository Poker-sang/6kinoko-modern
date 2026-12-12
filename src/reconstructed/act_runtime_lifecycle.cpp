#include "kinoko/directory_search.h"
#include "kinoko/act_ownership.hpp"
#include "kinoko/legacy_string.hpp"
#include "kinoko/act_frame.h"
#include "kinoko/act_resource.h"
#include "kinoko/act_resource_records.hpp"
#include "kinoko/stage_records.hpp"
#include "kinoko/act_runtime.h"
#include "kinoko/memory_access.hpp"
#include "kinoko/squirrel_pair.hpp"
#include <cstdlib>
#include <new>
#include <map>
#include <memory>
#include <system_error>
#include <utility>

namespace kinoko::act {
using Search = std::unique_ptr<KinokoDirectorySearch, decltype(&kinoko_directory_close)>;
struct FindState {
    std::map<int32_t, Search> entries;
};
}

namespace {
using namespace kinoko::act;
using kinoko::native::RecordView;

RecordView<RuntimeRecord> runtime(KinokoActRuntime *value) { return RecordView<RuntimeRecord>(value); }
int32_t* object_bytes(const RecordView<RuntimeRecord>& view) {
    return reinterpret_cast<int32_t*>(view.bytes(&RuntimeRecord::environment));
}
using FindMap = decltype(FindState::entries);
FindMap *finds(KinokoActRuntime *storage) {
    const auto state = storage ? runtime(storage).get(&RuntimeRecord::find_state) : nullptr;
    return state ? &state->entries : nullptr;
}
}

// Original 452150..4522C0. IDs count successful starts, independently of the
// number of live handles. Each search owns its current filename.
extern "C" int32_t kinoko_act_find_first(KinokoActRuntime *storage, const char* pattern) {
    auto* entries = finds(storage);
    if (!entries || !pattern) return 0;
    Search search(kinoko_directory_first(pattern), kinoko_directory_close);
    if (!search) return 0;
    const auto view = runtime(storage);
    const auto id = view.get(&RuntimeRecord::next_find_id) + uint32_t{1};
    try {
        // Original map assignment replaces an entry if the 32-bit ID wraps.
        entries->insert_or_assign(static_cast<int32_t>(id), std::move(search));
    } catch (const std::bad_alloc&) {
        return 0;
    }
    view.set(&RuntimeRecord::next_find_id, id);
    view.set(&RuntimeRecord::find_count, static_cast<uint32_t>(entries->size()));
    return static_cast<int32_t>(id);
}
extern "C" int32_t kinoko_act_find_next(KinokoActRuntime *storage, int32_t id) {
    auto* entries = finds(storage);
    if (!entries) return 0;
    const auto found = entries->find(id);
    return found != entries->end() && kinoko_directory_next(found->second.get());
}
extern "C" int32_t kinoko_act_find_close(KinokoActRuntime *storage, int32_t id) {
    auto* entries = finds(storage);
    if (!entries) return 0;
    const auto found = entries->find(id);
    if (found == entries->end()) return 0;
    auto* search = found->second.release();
    entries->erase(found); // Original erases even if the OS close fails.
    runtime(storage).set(&RuntimeRecord::find_count, static_cast<uint32_t>(entries->size()));
    return kinoko_directory_close(search);
}
extern "C" const char* kinoko_act_find_name(KinokoActRuntime *storage, int32_t id) {
    auto* entries = finds(storage);
    if (!entries) return nullptr;
    const auto found = entries->find(id);
    return found == entries->end() ? nullptr : kinoko_directory_name(found->second.get());
}

// Construct both owners before changing any of the borrowed record's fields.
extern "C" KinokoActRuntime *kinoko_act_runtime_initialize(
    KinokoActRuntime *storage, KinokoActSourceHolder *source_holder) try {
    if (!storage) return nullptr;
    auto owned_lock = std::make_unique<std::recursive_mutex>();
    auto searches = std::make_unique<FindState>();
    const RecordView<RuntimeRecord> view(storage);
    view.set(&RuntimeRecord::source_holder, source_holder);
    view.set(&RuntimeRecord::active_document, static_cast<KinokoActDocument *>(nullptr));
    view.set(&RuntimeRecord::active_holder, static_cast<KinokoActSourceHolder *>(nullptr));
    view.view(&RuntimeRecord::draw_commands).clear();
    view.view(&RuntimeRecord::draw_sprites).clear();
    view.set(&RuntimeRecord::find_count, uint32_t{0});
    view.set(&RuntimeRecord::find_state, searches.release());
    const auto name = view.view(&RuntimeRecord::name);
    name.set(&kinoko::legacy::StringRecord::capacity, uint32_t{15});
    name.set(&kinoko::legacy::StringRecord::length, uint32_t{0});
    *name.bytes(&kinoko::legacy::StringRecord::characters) = 0;
    view.set(&RuntimeRecord::current_time, int32_t{0});
    view.set(&RuntimeRecord::vm, static_cast<HSQUIRRELVM>(nullptr));
    view.set(&RuntimeRecord::stage_active, uint8_t{0});
    kinoko::script::pair::reset(object_bytes(view));
    view.set(&RuntimeRecord::render_target, static_cast<KinokoActResource*>(nullptr));
    view.set(&RuntimeRecord::next_find_id, uint32_t{0});
    view.set(&RuntimeRecord::wake_time, uint32_t{0});
    view.set(&RuntimeRecord::hidden, uint8_t{0});
    view.set(&RuntimeRecord::stage_properties, StagePropertyAliases{});
    view.set(&RuntimeRecord::lock, owned_lock.release());
    return storage;
} catch (const std::bad_alloc&) {
    return nullptr;
} catch (const std::system_error&) {
    return nullptr; // The platform could not create the recursive mutex.
}

// Preserve the recovered 450020/4513F0 order: stop, unregister, find handles,
// lock, name, vectors, storage, cloned ACT, then the external VM reference.
extern "C" void kinoko_act_runtime_dispose(KinokoActRuntime *storage) {
    if (!storage) return;
    const auto view = runtime(storage);
    kinoko_act_end_stage(storage, nullptr);
    const auto environment = kinoko::script::pair::read(object_bytes(view));
    const kinoko::legacy::StringView name(view.bytes(&RuntimeRecord::name));
    if (auto* vm = view.get(&RuntimeRecord::vm); vm && sq_type(environment) == OT_TABLE && name.length()) {
        kinoko::script::StackTop stack(vm);
        sq_pushobject(vm, environment);
        sq_pushstring(vm, name.data(), -1);
        sq_deleteslot(vm, -2, SQFalse);
    }
    delete view.get(&RuntimeRecord::find_state);
    view.set(&RuntimeRecord::find_state, static_cast<FindState *>(nullptr));
    view.set(&RuntimeRecord::find_count, uint32_t{0});
    delete view.get(&RuntimeRecord::lock);
    view.set(&RuntimeRecord::lock, static_cast<std::recursive_mutex*>(nullptr));
    name.destroy();
    // The existing recovered cleanup clears the first word, not the whole SSO buffer.
    std::memset(view.bytes(&RuntimeRecord::name), 0, sizeof(uint32_t));
    view.view(&RuntimeRecord::name).set(&kinoko::legacy::StringRecord::length, uint32_t{0});
    view.view(&RuntimeRecord::name).set(&kinoko::legacy::StringRecord::capacity, uint32_t{15});
    kinoko_act_draw_storage_destroy(storage);
    std::free(view.get(&RuntimeRecord::active_holder));
    view.set(&RuntimeRecord::active_holder, static_cast<KinokoActSourceHolder *>(nullptr));
    const auto act = view.get(&RuntimeRecord::active_document);
    kinoko::act::delete_document(act);
    view.set(&RuntimeRecord::active_document, static_cast<KinokoActDocument *>(nullptr));
    // The virtual document destructor can replace both halves of the binding.
    const auto current = kinoko::script::pair::read(object_bytes(view));
    if (auto* vm = view.get(&RuntimeRecord::vm); vm && (sq_type(current) & SQOBJECT_REF_COUNTED))
        kinoko::script::pair::release(vm, object_bytes(view));
    kinoko::script::pair::reset(object_bytes(view));
    view.set(&RuntimeRecord::vm, static_cast<HSQUIRRELVM>(nullptr));
}
