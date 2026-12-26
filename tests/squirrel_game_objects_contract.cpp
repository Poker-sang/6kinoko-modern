#include "kinoko/act_host.h"
#include "kinoko/act_layer_storage.hpp"
#include "kinoko/act_mesh.hpp"
#include "kinoko/act_resource_records.hpp"
#include "kinoko/act_runtime.h"
#include "kinoko/act_texture_resource.hpp"
#include "kinoko/graphics_types.hpp"
#include "kinoko/map_layout_records.hpp"
#include "kinoko/map_render.h"
#include "kinoko/script_callbacks.h"
#include "kinoko/script_file.h"
#include "kinoko/squirrel_game_objects.h"
#include "kinoko/squirrel_host_compat.h"
#include "kinoko/squirrel_pair.hpp"
#include "kinoko/sqrat_object_bridge.h"
#include "squirrel_bridge_test_support.hpp"
#include <cstdlib>
#include <memory>
#include <vector>

static_assert(!noexcept(kinoko_script_load_file(nullptr, nullptr)), "SqPlus file load may throw across C linkage");
static_assert(!noexcept(kinoko_script_compile_file_argument(nullptr, nullptr, nullptr, 0, 0, 0)), "owning argument must unwind on file errors");

extern "C" {
struct SQVM *kinoko_primary_vm = nullptr;
char kinoko_sqrat_trace_enabled = 0;
const void* kinoko_squirrel_object_vtable(void) { static const int tag = 1; return &tag; }
const void* kinoko_sqrat_object_vtable(void) { static const int tag = 2; return &tag; }
const void* kinoko_sqrat_root_vtable(void) { static const int tag = 3; return &tag; }
void* kinoko_native_void_type(void) { static int tag = 4; return &tag; }
void kinoko_trace(const char*) {}
void kinoko_trace_i32(const char*, int32_t) {}
void kinoko_trace_squirrel_name(const char*, int32_t) {}
void kinoko_host_free_allocation(int32_t* value) { std::free(value); }
int32_t kinoko_resource2d_class_pair[sizeof(HSQOBJECT) / sizeof(int32_t)] = {OT_NULL};
const KinokoActHostSymbols* kinoko_act_host_symbols() {
    static const KinokoActHostSymbols symbols{};
    return &symbols;
}
kinoko_mcd_chip* kinoko_mcd_find_chip(kinoko_mcd_data* data, uint32_t id) {
    for (uint32_t i = 0; i < data->chip_count; ++i)
        if (data->chips[i].chip_id == id) return &data->chips[i];
    return nullptr;
}
int32_t kinoko_publish_mesh_resource_class(SQVM*, void*, int32_t*) { return 0; }
}
int32_t kinoko_publish_chip_resource_class(SQVM*, void*, int32_t*) { return 0; }
namespace kinoko::mesh {
const void* resource_methods() { static int tag; return &tag; }
}
namespace {
using namespace bridge_test;
using kinoko::script::ObjectView;
using kinoko::script::ObjectStorage;
using kinoko::script::data_bits;
int releases = 0;
int native = 31337;
SQInteger release_native(SQUserPointer value, SQInteger) {
    require(value == &native,"release native instance pointer"); ++releases; return 0;
}
SQInteger release_userdata(SQUserPointer, SQInteger) { ++releases; return 0; }
HSQOBJECT empty() { HSQOBJECT value; sq_resetobject(&value); return value; }
SQVM* exchange_vm(SQVM* value) {
    receiver = value;
    return std::exchange(kinoko_primary_vm, value);
}
void destroy(Pair& value) {
    auto old=value.get(); sq_release(value.vm,&old); value.write(empty());
}
void root(HSQUIRRELVM vm, Pair& value) { sq_pushroottable(vm); value.capture(); }
void erase_slot(HSQUIRRELVM vm, const Pair& object, const char* name) {
    Top restore(vm); object.push(); sq_pushstring(vm,name,-1);
    require(SQ_SUCCEEDED(sq_deleteslot(vm,-2,SQFalse)),"delete test slot");
}
void constructors(HSQUIRRELVM vm) {
    Top restore(vm);
    evaluate(vm,"ctor_calls <- 0;\nclass Bound { constructor() { ++ctor_calls; } }\n");
    Pair class_value(vm), parent(vm), bound(vm), unbound(vm), wrong(vm);
    evaluate(vm,"return Bound;",&class_value); root(vm,parent);
    const auto base=sq_gettop(vm); const auto before=releases;
    require(kinoko_create_bound_instance(vm, parent.data(), "bound", class_value.data(), &native, bound.data())==1,"create/publish instance");
    require(kinoko_create_unbound_instance(vm, class_value.data(), &native, unbound.data())==1,"create unbound instance");
    top(vm,base,"instance creation balances stack");
    evaluate(vm,"if (ctor_calls != 0) throw \"constructor executed\";\nif (typeof bound != \"instance\") throw \"published type\";\n");
    for (auto* object : {&bound,&unbound}) {
        object->push(); SQUserPointer value=nullptr;
        require(SQ_SUCCEEDED(sq_getinstanceup(vm,-1,&value,nullptr)) && value==&native,"instance pointer");
        sq_setreleasehook(vm,-1,release_native); sq_pop(vm,1);
    }
    const kinoko::act::ScriptValueStorage unchanged{17, 29};
    auto output = unchanged;
    require(!kinoko_create_unbound_instance(vm, wrong.data(), &native, output.data()) && output==unchanged,"invalid class preserves outputs");
    // The supplied 2.2.2 sq_newslot returns SQ_OK for a non-table/class parent,
    // without publishing anything. Preserve the recovered helper's success and
    // its owned instance output instead of inventing a failure for this case.
    require(kinoko_create_bound_instance(vm, wrong.data(), "unpublished", class_value.data(), &native, output.data())==1,
        "non-table parent retains 2.2.2 newslot success convention");
    auto unpublished=load<HSQOBJECT>(output.data());
    require(unpublished._type==OT_INSTANCE && data_bits(unpublished)!=0,"unpublished instance output is owned");
    require(sq_release(vm,&unpublished)==SQTrue,"release unpublished output handle");
    top(vm,base,"nonpublishing newslot path balances stack");
    erase_slot(vm,parent,"bound"); require(releases==before,"external bound handle survives slot deletion");
    destroy(bound); destroy(unbound); require(releases==before+2,"instances release exactly once");
}
struct ChipLookup {
    kinoko::map::LayoutRecord layout{};
    kinoko::map::PlacementBuffer next_placements{};
    kinoko::act::ChipResource resource;
    std::shared_ptr<kinoko_mcd_data> next_data;
    int calls = 0;
};
SQInteger reload_on_lookup(HSQUIRRELVM vm) {
    SQUserPointer capture = nullptr;
    if (SQ_FAILED(sq_getuserpointer(vm, -1, &capture))) return sq_throwerror(vm, "missing lookup fixture");
    auto& lookup = *static_cast<ChipLookup*>(capture);
    const auto key = get_string(vm, 2);
    ++lookup.calls;
    if (key == "ChipLayout") lookup.layout.placements = lookup.next_placements;
    else if (key == "ChipInfo") lookup.resource.data = lookup.next_data;
    else return sq_throwerror(vm, "unexpected class lookup");
    return SQ_SUCCEEDED(sq_newclass(vm, SQFalse)) ? 1 : SQ_ERROR;
}
void chip_views(HSQUIRRELVM vm) {
    Top restore(vm);
    ChipLookup lookup;
    sq_pushroottable(vm);
    sq_newtable(vm);
    sq_pushstring(vm, "_get", -1);
    sq_pushuserpointer(vm, &lookup);
    sq_newclosure(vm, reload_on_lookup, 1);
    require(SQ_SUCCEEDED(sq_newslot(vm, -3, SQFalse)), "install chip class lookup");
    require(SQ_SUCCEEDED(sq_setdelegate(vm, -2)), "delegate chip class lookup");
    const auto push_method = [vm](SQFUNCTION method, void* owner) {
        sq_newclosure(vm, method, 0);
        require(SQ_SUCCEEDED(sq_newclass(vm, SQFalse)) && SQ_SUCCEEDED(sq_createinstance(vm, -1)),
                "make chip query receiver");
        sq_remove(vm, -2);
        require(SQ_SUCCEEDED(sq_setinstanceup(vm, -1, owner)), "bind chip query receiver");
    };
    const auto query = [&](SQFUNCTION method, void* owner, SQInteger key) -> void* {
        Top restore(vm);
        push_method(method, owner);
        sq_pushinteger(vm, key);
        require(SQ_SUCCEEDED(kinoko_sq_call(vm, 2, SQTrue, SQFalse)), "call chip query");
        if (sq_gettype(vm, -1) == OT_NULL) return nullptr;
        SQUserPointer result = nullptr;
        require(SQ_SUCCEEDED(sq_getinstanceup(vm, -1, &result, nullptr)) && result, "bound chip view");
        return result;
    };
    kinoko::map::Placement initial[2]{}, replacement[2]{};
    lookup.layout.placements = {initial, initial + 2, nullptr};
    lookup.next_placements = {replacement, replacement + 2, nullptr};
    require(!query(kinoko_map_get_chip_layout, &lookup.layout, 2) && !lookup.calls,
            "out-of-range placement skips script lookup");
    require(query(kinoko_map_get_chip_layout, &lookup.layout, 1) == replacement + 1,
            "placement comes from the replacement buffer");
    lookup.next_placements.end = replacement + 1;
    require(!query(kinoko_map_get_chip_layout, &lookup.layout, 1), "shortened layout returns null");

    kinoko_mcd_chip before[] = {{7}}, after[] = {{3}, {7}}, reloaded[] = {{5}, {7}};
    lookup.resource.data = std::make_shared<kinoko_mcd_data>();
    lookup.resource.data->chip_count = 1;
    require(!query(kinoko_resource_get_chip_info, &lookup.resource, 7) && lookup.calls == 2,
            "missing chip storage skips script lookup");
    lookup.resource.data->chips = before;
    lookup.next_data = std::make_shared<kinoko_mcd_data>(kinoko_mcd_data{2, after});
    require(query(kinoko_resource_get_chip_info, &lookup.resource, 7) == after[1].bytes,
            "reloaded chip follows its ID to a new index");
    lookup.next_data = std::make_shared<kinoko_mcd_data>(kinoko_mcd_data{2, reloaded});
    require(query(kinoko_resource_get_chip_info, &lookup.resource, 7) == reloaded[1].bytes,
            "unchanged chip index still uses the new storage");
    const auto arrange = [&] {
        Top restore(vm);
        push_method(kinoko_map_prearrangement, &lookup.layout);
        require(SQ_SUCCEEDED(kinoko_sq_call(vm, 1, SQTrue, SQFalse)), "call PreArrangement");
        return get_integer(vm);
    };
    lookup.layout.cached_chip_resource = reinterpret_cast<KinokoActResource*>(&lookup.resource);
    lookup.layout.maximum_chip_id = 0;
    require(arrange() == kinoko::graphics::error_failure, "chip ID beyond the index returns failure to the VM");
    lookup.layout.maximum_chip_id = -1;
    require(arrange() == 0 && lookup.layout.maximum_chip_id == 7, "retry rebuilds the index");
    kinoko_clear_map_layout(reinterpret_cast<KinokoActLayout*>(&lookup.layout));
    lookup.next_data.reset();
    require(!query(kinoko_resource_get_chip_info, &lookup.resource, 7), "unloaded chip returns null");
    sq_pushnull(vm);
    require(SQ_SUCCEEDED(sq_setdelegate(vm, -2)), "remove chip lookup delegate");
}
void resource_class_cache(HSQUIRRELVM vm) {
    Top restore(vm);
    kinoko::act::TextureResource texture;
    texture.methods = &texture;
    Pair result(vm);
    sq_pushinteger(vm, 42);
    result.capture();
    const auto unchanged = result.words;
    const auto get_class = [&] {
        return kinoko_get_act_resource_class(vm, reinterpret_cast<KinokoActResource*>(&texture), result.data());
    };
    auto* cache = kinoko_resource2d_class_pair;
    require(kinoko_sqrat_new_table(vm, cache), "non-class cache fixture");
    require(!get_class() && result.words == unchanged, "non-class preserves output");
    auto table = kinoko::script::pair::read(cache);
    require(sq_release(vm, &table) == SQTrue, "rejected table has no extra external reference");
    kinoko::script::pair::write(cache, kinoko::script::borrowed_value(OT_CLASS, 0));
    require(!get_class() && result.words == unchanged, "empty class preserves output");
    kinoko::script::pair::reset(cache);
    require(kinoko_sqrat_new_class(vm, cache), "resource class fixture");
    auto klass = kinoko::script::pair::read(cache);
    require(get_class() && result.get()._type == OT_CLASS && result.get()._unVal.pClass == klass._unVal.pClass,
            "cache returns the same resource class");
    kinoko_sqrat_release_pair(vm, cache);
    require(sq_release(vm, &klass) == SQTrue, "result owns one external reference after clearing cache");
    result.write(empty());
}
struct ReleaseProbe {
    const void* slot;
    HSQOBJECT seen{};
    bool called = false;
};
SQInteger observe_release(SQUserPointer payload, SQInteger) {
    auto* probe = load<ReleaseProbe*>(payload);
    probe->seen = load<HSQOBJECT>(probe->slot);
    probe->called = true;
    return 0;
}
void watch_table_release(Pair& table, ReleaseProbe& probe) {
    auto vm = table.vm;
    table.push();
    sq_pushstring(vm, "observer", -1);
    store(sq_newuserdata(vm, sizeof(&probe)), &probe);
    sq_setreleasehook(vm, -1, observe_release);
    require(SQ_SUCCEEDED(sq_newslot(vm, -3, SQFalse)), "attach release observer");
    sq_pop(vm, 1);
}
void resource_roots(HSQUIRRELVM vm) {
    Top restore(vm);
    Pair table(vm), weak(vm);
    sq_newtable(vm); table.capture();
    table.push(); sq_weakref(vm,-1); weak.capture(); sq_pop(vm,1);
    using R = kinoko::act::RuntimeRecord;
    std::array<unsigned char,sizeof(R)+2> storage; storage.fill(0xa7);
    auto* resource=storage.data()+1; // Deliberately unaligned legacy storage.
    store(resource+offsetof(R,vm), vm); store(resource+offsetof(R,environment),empty());
    ReleaseProbe probe{resource + offsetof(R, environment)};
    watch_table_release(table, probe);
    require(kinoko_bind_act_resource_root(resource, vm, table.data())==1,"bind resource root");
    destroy(table); // The resource is now the table's only strong owner.
    require(kinoko_bind_act_resource_root(resource, vm, reinterpret_cast<int32_t*>(resource+offsetof(R,environment)))==1,"self-rebinding retains last root");
    weak.push(); require(SQ_SUCCEEDED(sq_getweakrefval(vm,-1)) && sq_gettype(vm,-1)==OT_TABLE,"self-bind does not invalidate weakref"); sq_pop(vm,2);
    Pair next(vm);
    sq_newtable(vm); next.capture();
    require(kinoko_bind_act_resource_root(resource, vm, next.data()), "replace resource root");
    require(probe.called && probe.seen._type == OT_TABLE && data_bits(probe.seen) == data_bits(next.get()),
            "old root release observes the new resource table");
    auto value=load<HSQOBJECT>(resource+offsetof(R,environment)); sq_release(vm,&value); store(resource+offsetof(R,environment),empty());
    weak.push(); sq_getweakrefval(vm,-1); require(sq_gettype(vm,-1)==OT_NULL,"last root releases table"); sq_pop(vm,2);
    for (size_t i=0;i<storage.size();++i) if(i<1+offsetof(R,vm) || i>=1+offsetof(R,environment)+sizeof(R::environment)) require(storage[i]==0xa7,"resource root canaries");
}
struct CallbackLookup {
    kinoko::act::ActCallbackRecord slot;
    kinoko::act::LayerObjectRecord source;
    HSQOBJECT result;
    int calls = 0;
};
SQInteger capture_during_lookup(HSQUIRRELVM vm) {
    SQUserPointer capture = nullptr;
    if (SQ_FAILED(sq_getuserpointer(vm, -1, &capture))) return sq_throwerror(vm, "missing callback fixture");
    auto& lookup = *static_cast<CallbackLookup*>(capture);
    if (++lookup.calls != 1) return sq_throwerror(vm, "unexpected recursive lookup");
    kinoko_copy_act_callback(vm, &lookup.slot, 0, &lookup.source, "Update");
    if (data_bits(load<HSQOBJECT>(lookup.slot.closure.data())) != data_bits(lookup.result))
        return sq_throwerror(vm, "nested capture failed");
    sq_pushobject(vm, lookup.result);
    return 1;
}
void reentrant_callback(HSQUIRRELVM vm) {
    Top restore(vm);
    Pair table(vm), closure(vm);
    sq_newtable(vm); table.capture();
    evaluate(vm, "return function() { return 23; };", &closure);
    require(kinoko_sqrat_set_pair(vm, table.data(), "Update", closure.data()), "publish nested callback");
    CallbackLookup lookup{{vm, {OT_NULL}, {OT_NULL}},
                          {kinoko_sqrat_object_vtable(), vm, table.words, 0, {}}, closure.get()};
    ReleaseProbe probe{lookup.slot.closure.data()};
    watch_table_release(table, probe);
    table.push();
    sq_newtable(vm);
    sq_pushstring(vm, "_get", -1);
    sq_pushuserpointer(vm, &lookup);
    sq_newclosure(vm, capture_during_lookup, 1);
    require(SQ_SUCCEEDED(sq_newslot(vm, -3, SQFalse)) && SQ_SUCCEEDED(sq_setdelegate(vm, -2)),
            "install reentrant callback lookup");
    sq_pop(vm, 1);
    kinoko_copy_act_callback(vm, &lookup.slot, 0, &lookup.source, "FromDelegate");
    require(lookup.calls == 1 && data_bits(load<HSQOBJECT>(lookup.slot.closure.data())) == data_bits(closure.get()),
            "nested lookup publishes the returned closure");
    destroy(table);
    kinoko_release_act_callback(&lookup.slot);
    require(probe.called && probe.seen._type == OT_NULL, "environment release observes the cleared callback");
    auto value = closure.get();
    require(sq_release(vm, &value) == SQTrue, "reentrant replacement leaves no extra closure handle");
    closure.write(empty());
}
void callbacks(HSQUIRRELVM vm) {
    Top restore(vm);
    Pair table(vm), closure(vm), weak_table(vm), weak_closure(vm);
    sq_newtable(vm); table.capture();
    evaluate(vm,"return function() { return 17; };",&closure);
    require(kinoko_sqrat_set_pair(vm, table.data(), "Update", closure.data()),"publish callback");
    kinoko::act::LayerObjectRecord object{kinoko_sqrat_object_vtable(), vm, table.words, 0, {}};
    using Callback = kinoko::act::ActCallbackRecord;
    std::array<unsigned char, sizeof(kinoko::act::ScriptStorageRecord) + 2> script;
    script.fill(0xa7);
    constexpr int32_t offset = 1 + offsetof(kinoko::act::ScriptStorageRecord, update);
    auto* record = script.data() + offset;
    store(record + offsetof(Callback, vm), vm);
    store(record + offsetof(Callback, environment), empty());
    store(record + offsetof(Callback, closure), empty());
    const auto before=script;
    auto environment=table.get(), function=closure.get();
    table.push(); sq_weakref(vm,-1); weak_table.capture(); sq_pop(vm,1);
    closure.push(); sq_weakref(vm,-1); weak_closure.capture(); sq_pop(vm,1);
    auto has_extra_handle = [&](HSQOBJECT value) {
        sq_pushobject(vm,value); // Keep internal ownership during the probe.
        const auto last = sq_release(vm,&value);
        sq_addref(vm,&value); sq_pop(vm,1);
        return last == SQFalse;
    };
    kinoko_copy_act_callback(vm, script.data(), offset, &object, "Update");
    require(load<SQVM*>(record + offsetof(Callback, vm)) == vm,"callback stores actual VM");
    require(data_bits(load<HSQOBJECT>(record + offsetof(Callback, environment)))==data_bits(environment),"callback environment");
    require(data_bits(load<HSQOBJECT>(record + offsetof(Callback, closure)))==data_bits(function),"callback closure");
    require(has_extra_handle(environment) && has_extra_handle(function),"callback owns both pairs independently");
    kinoko_copy_act_callback(vm, script.data(), offset, &object, "Update");
    require(has_extra_handle(environment) && has_extra_handle(function),"callback replacement balances handles");
    kinoko_release_act_callback(record);
    kinoko_release_act_callback(record);
    require(!has_extra_handle(environment) && !has_extra_handle(function),"source callback destruction is balanced and repeatable");
    kinoko_copy_act_callback(vm, script.data(), offset, &object, "Update");
    kinoko_copy_act_callback(vm, script.data(), offset, &object, "Missing");
    require(load<HSQOBJECT>(record + offsetof(Callback, environment))._type==OT_NULL && load<HSQOBJECT>(record + offsetof(Callback, closure))._type==OT_NULL,"missing callback clears old pairs");
    require(!has_extra_handle(environment) && !has_extra_handle(function),"missing lookup releases callback references");
    for (auto* owner : {&table,&closure}) {
        auto value=owner->get();
        require(sq_release(vm,&value)==SQTrue,"callback external handles fully released");
        owner->write(empty());
    }
    // 2.2.2's _OP_RETURN stores its result in SQVM::temp_reg, an INTERNAL
    // reference that outlives sq_call. Overwrite it by executing a real return,
    // not by clearing VM internals or collecting away an external-ref leak.
    weak_closure.push(); sq_getweakrefval(vm,-1);
    require(sq_gettype(vm,-1)==OT_CLOSURE,"source return register retains closure"); sq_pop(vm,2);
    evaluate(vm,"return null;");
    for (auto* weak : {&weak_table,&weak_closure}) {
        weak->push(); sq_getweakrefval(vm,-1);
        require(sq_gettype(vm,-1)==OT_NULL,"callback replacement leaves no leaked external handle"); sq_pop(vm,2);
    }
    for(size_t i=0;i<script.size();++i) if(i<offset || i >= offset + sizeof(Callback)) require(script[i]==before[i],"callback neighbor canaries");
}
SQInteger write_bytecode(SQUserPointer destination, SQUserPointer data, SQInteger length) {
    auto& output=*static_cast<std::vector<unsigned char>*>(destination);
    const auto* first=static_cast<unsigned char*>(data); output.insert(output.end(),first,first+length); return length;
}
std::vector<unsigned char> bytecode(HSQUIRRELVM vm, const char* source) {
    Top restore(vm); std::vector<unsigned char> data;
    require(SQ_SUCCEEDED(sq_compilebuffer(vm,source,static_cast<SQInteger>(std::strlen(source)),"embedded-contract",SQFalse)),"compile embedded source");
    require(SQ_SUCCEEDED(sq_writeclosure(vm,write_bytecode,&data)),"serialize real bytecode"); return data;
}
void embedded(HSQUIRRELVM vm) {
    Top restore(vm); Pair environment(vm); sq_newtable(vm); environment.capture();
    auto data=bytecode(vm,"this.answer <- 713;\n");
    kinoko::act::ScriptStorageRecord script{};
    script.bytes = data.data();
    script.size = static_cast<uint32_t>(data.size());
    sq_pushinteger(vm,812); const auto base=sq_gettop(vm);
    require(kinoko_execute_embedded_act_script(vm, &script, environment.data())==1,"load and execute supplied bytecode");
    top(vm,base,"embedded execution restores stack"); require(get_integer(vm)==812,"embedded sentinel survives");
    environment.push(); sq_pushstring(vm,"answer",-1); require(SQ_SUCCEEDED(sq_get(vm,-2)) && get_integer(vm)==713,"uses supplied environment, not root"); sq_pop(vm,2);
    for(int32_t truncated : {0,1,2,7,static_cast<int32_t>(data.size()-1)}) {
        script.size = static_cast<uint32_t>(truncated);
        require(kinoko_execute_embedded_act_script(vm, &script, environment.data())==0,"truncated bytecode rejected");
        top(vm,base,"failed read restores stack");
    }
    auto throwing=bytecode(vm,"throw \"embedded failure\";\n");
    script.bytes = throwing.data();
    script.size = static_cast<uint32_t>(throwing.size());
    require(!kinoko_execute_embedded_act_script(vm, &script, environment.data()),"script execution failure reported"); top(vm,base,"throwing closure cleanup");
    unsigned char raw[5]={1,2,3,4,5}, result[9]; std::memset(result,0xa7,sizeof(result));
    KinokoScriptMemoryReader stream{raw, 5, raw};
    require(kinoko_script_read_memory(&stream,result+1,3)==3,"partial stream read");
    require(kinoko_script_read_memory(&stream,result+4,9)==2,"clamped final stream read");
    require(kinoko_script_read_memory(&stream,result+6,1)==0,"stream EOF");
    require(result[0]==0xa7 && result[6]==0xa7 && std::memcmp(result+1,raw,5)==0,"read length and canaries");
    const auto exhausted=stream;
    require(kinoko_script_read_memory(&stream,result,-1)==0 && stream.base == exhausted.base &&
        stream.size == exhausted.size && stream.cursor == exhausted.cursor,"negative request is nonmutating");
}
SQRESULT text_call(HSQUIRRELVM vm, SQInteger count, SQBool result, SQBool errors) {
    require(count == 1 && result == SQTrue && errors == SQTrue, "text script call flags");
    return kinoko_sq_call(vm, count, result, errors);
}
void text_scripts(HSQUIRRELVM vm) {
    Top restore(vm);
    const auto base = sq_gettop(vm);
    auto run = [&](const char* source, const HSQOBJECT* environment) {
        kinoko::script::upstream::sqplus_compile_and_run(vm, source,
            "script-file-contract.nut", environment, text_call);
    };
    run("return 42;", nullptr);
    top(vm, base, "text root execution balances stack");
    Pair environment(vm); sq_newtable(vm); environment.capture();
    auto scope = environment.get();
    run("this.answer <- 713; return this;", &scope);
    top(vm, base, "text custom environment balances stack");
    environment.push(); sq_pushstring(vm, "answer", -1);
    require(SQ_SUCCEEDED(sq_get(vm, -2)) && get_integer(vm) == 713,
        "text executes in supplied environment");
    sq_pop(vm, 2);
    HSQOBJECT null_scope; sq_resetobject(&null_scope);
    run("if (this != null) throw \"unexpected root fallback\";", &null_scope);
    top(vm, base, "text explicit null does not use root");
    for (const char* source : {"local = ;", "throw \"text failure\";"}) {
        bool threw = false;
        try { run(source, nullptr); } catch (...) { threw = true; }
        require(threw, "text compile/run failures preserve SqPlus exception policy");
        top(vm, base + 1, "SqPlus exception retains last-error object");
        sq_settop(vm, base);
    }
}
void values(HSQUIRRELVM vm) {
    Top restore(vm);
    std::array<int32_t, sizeof(ObjectStorage) / sizeof(int32_t)> object{}, copy{};
    const char raw[5]={'a','b','\0','c','d'};
    require(kinoko_squirrel_object_from_string(object.data(),raw,5),"construct from bounded string");
    const char* text=nullptr; require(kinoko_squirrel_object_string(object.data(),&text) && std::string(text)=="ab","embedded NUL retains old string semantics");
    require(kinoko_squirrel_object_copy(copy.data(),object.data()),"construct owned copy");
    require(kinoko_squirrel_object_copy(copy.data(),copy.data()),"self-copy keeps owned value");
    const auto slot=kinoko_push_script_object(vm, copy.data());
    require(slot==kinoko_sq_get_up(vm, -1) && get_string(vm)=="ab","push returns source slot address"); sq_pop(vm,1);
    kinoko_sqplus_object_destroy(object.data());
    require(kinoko_squirrel_object_string(copy.data(),&text) && std::string(text)=="ab","copy survives source destruction");
    kinoko_sqplus_object_destroy(copy.data());
    require(kinoko_squirrel_object_from_pair(object.data(),OT_INTEGER,-71),"integer pair construction");
    text=raw; require(!kinoko_squirrel_object_string(object.data(),&text) && text==raw,"failed string conversion leaves output");
    const auto previous=object;
    require(!kinoko_squirrel_object_from_string(object.data(),raw,0x1000001u) && object==previous,"oversized length rejected before read/write");
    kinoko_sqplus_object_destroy(object.data());
    require(kinoko_squirrel_object_from_string(object.data(),raw,0),"empty string construction");
    require(kinoko_squirrel_object_string(object.data(),&text) && !*text,"zero length is empty"); kinoko_sqplus_object_destroy(object.data());
    require(kinoko_squirrel_object_from_string(object.data(),raw,2),"nonterminated bounded prefix");
    require(kinoko_squirrel_object_string(object.data(),&text) && std::string(text)=="ab","bounded no-overread text"); kinoko_sqplus_object_destroy(object.data());
}
void callback_call(HSQUIRRELVM vm) {
    Top restore(vm); Pair closure(vm), environment(vm); root(vm,environment);
    KinokoScriptCallback state{};
    state.vm = vm;
    ObjectView(&state.environment).write(environment.get());
    KinokoOwnedObjectWords temporary{};
    for(bool fail : {false,true}) {
        evaluate(vm,fail ? "return function(arg) { throw \"failed\"; };" : "return function(arg) { if (arg != 93) throw \"arg\";\nreturn 77; };",&closure);
        ObjectView(&state.closure).write(closure.get());
        ObjectView value(&temporary); value.initialize(kinoko_squirrel_object_vtable());
        sq_newuserdata(vm,4); sq_setreleasehook(vm,-1,release_userdata); value.capture(vm,-1); sq_pop(vm,1);
        const auto before=releases; const auto base=sq_gettop(vm);
        const auto result=kinoko_script_callback_invoke_owned(&state, &temporary, OT_INTEGER, 93);
        require(fail ? SQ_FAILED(result) : SQ_SUCCEEDED(result),"callback forwards call status");
        require(releases==before+1 && value.value()._type==OT_NULL,"temporary consumed on either call result");
        top(vm,base+(fail ? 1 : 0),"success pops closure/result; failure retains closure");
        sq_settop(vm,base);
    }
}
}
int main() {
    try {
        for(int pass=0;pass<8;++pass) {
            Machine machine; auto vm=machine.get();
            kinoko_primary_vm = vm; receiver = vm; kinoko_sq_set_context_exchange(exchange_vm);
            constructors(vm); chip_views(vm); resource_class_cache(vm); resource_roots(vm);
            callbacks(vm); reentrant_callback(vm); embedded(vm); values(vm); callback_call(vm); text_scripts(vm);
            sq_newthread(vm,64); HSQUIRRELVM child=nullptr; sq_getthread(vm,-1,&child);
            embedded(child); callbacks(child); reentrant_callback(child);
            require(kinoko_primary_vm==vm,"child execution restores host VM");
            sq_pop(vm,1); top(vm,0,"all root test operations balanced");
            std::printf("game objects pass %d: construction, bytecode, callback, strings, ownership OK\n",pass+1);
            kinoko_primary_vm=nullptr;
        }
        return 0;
    } catch(const std::exception& error) { std::fprintf(stderr,"FAIL: %s\n",error.what()); return 1; }
}
