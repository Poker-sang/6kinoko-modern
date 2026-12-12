#include "kinoko/act_frame.h"
#include "kinoko/act_resource.h"
#include "kinoko/act_resource_records.hpp"
#include "kinoko/directory_search.h"
#include "kinoko/legacy_string.hpp"
#include "kinoko/stage_records.hpp"
#include "kinoko/squirrel_pair.hpp"
#include "allocation_failure.hpp"
#include "squirrel_bridge_test_support.hpp"

using namespace bridge_test;
using kinoko::test::allocations_before_failure;
struct KinokoDirectorySearch { const char* name; };

namespace {
KinokoDirectorySearch search{};
int closes;
bool fail_insert, fail_close;
}

extern "C" {
void kinoko_trace(const char*) {}
void kinoko_trace_i32(const char*, int32_t) {}
int32_t __fastcall kinoko_act_end_stage(KinokoActRuntime*, void*) { return 0; }
void kinoko_act_draw_storage_destroy(KinokoActRuntime*) {}
KinokoDirectorySearch* kinoko_directory_first(const char* pattern) {
    if (fail_insert) allocations_before_failure = 0;
    search.name = pattern;
    return &search;
}
int kinoko_directory_next(KinokoDirectorySearch*) { return 0; }
const char* kinoko_directory_name(const KinokoDirectorySearch* current) { return current->name; }
int kinoko_directory_close(KinokoDirectorySearch* current) {
    require(current == &search, "close the acquired search");
    ++closes;
    return !fail_close;
}
}

int main() {
    kinoko::act::RuntimeRecord record{};
    record.unknown188 = 0xa5;
    KinokoActSourceHolder source{};
    auto* runtime = reinterpret_cast<KinokoActRuntime*>(&record);
    require(!kinoko_act_runtime_initialize(nullptr, &source), "reject missing storage");
    for (int count = 0; ; ++count) {
        allocations_before_failure = count;
        auto* initialized = kinoko_act_runtime_initialize(runtime, &source);
        const bool injected = allocations_before_failure < 0;
        allocations_before_failure = -1;
        if (initialized) {
            require(!injected && initialized == runtime && count > 0, "retry after allocation failure");
            break;
        }
        require(injected && !record.source_holder && !record.lock && !record.find_state,
            "failed construction publishes no borrowed or owned fields");
    }
    require(record.unknown188 == 0xa5 && record.source_holder == &source, "preserve caller storage");
    fail_insert = true;
    require(!kinoko_act_find_first(runtime, "discarded") && !record.find_count && closes == 1,
        "failed insertion closes its search");
    fail_insert = false;
    const auto id = kinoko_act_find_first(runtime, "first");
    require(id == 1 && record.find_count == 1 && std::string(kinoko_act_find_name(runtime, id)) == "first",
        "only a successful search consumes an ID");
    fail_close = true;
    require(!kinoko_act_find_close(runtime, id) && closes == 2 && !record.find_count &&
        !kinoko_act_find_name(runtime, id), "failed close still unregisters the search");
    fail_close = false;
    require(kinoko_act_find_first(runtime, "owned") == 2, "subsequent search has a new ID");

    Machine machine;
    auto* vm = record.vm = machine.get();
    Pair table(vm);
    evaluate(vm, "return { fixture = 7 };", &table);
    auto environment = table.get();
    sq_addref(vm, &environment);
    kinoko::script::pair::write(record.environment.data(), environment);
    require(kinoko::legacy::StringView(&record.name).assign("fixture", 7), "runtime name");
    sq_pushinteger(vm, 123);
    kinoko_act_runtime_dispose(runtime);
    require(closes == 3 && !record.find_state && !record.lock && !record.vm, "dispose all remaining owners");
    require(sq_gettop(vm) == 1 && get_integer(vm) == 123, "cleanup restores the VM stack");
    table.push();
    sq_pushstring(vm, "fixture", -1);
    require(SQ_FAILED(sq_rawget(vm, -2)), "cleanup removes its environment slot");
}
