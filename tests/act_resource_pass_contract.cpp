#include "kinoko/act_texture_resource.hpp"
// Actual 4289C0 implementation with virtual resource endpoints as fixtures.
#include "kinoko/act_document.h"
#include "kinoko/act_document_records.hpp"
#include "kinoko/act_method_dispatch.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

using namespace kinoko::act;
struct Resource {
    TextureResource image;
    const char* type;
    int id;
    uint8_t result;
    Resource(void** table, int width, int height, const char* kind, int number, uint8_t status)
        : type(kind), id(number), result(status) { image.methods = table; image.width = width; image.height = height; }
};
static std::string calls;
static DocumentRecord document{};
static DocumentPointerSpan<ResourceRecord> replacement{};
static bool replace_on_load;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "resource pass line %d: %s\n", __LINE__, #x); std::abort(); } } while (0)
uint8_t __fastcall query(void* receiver, void*, const void* type, void* result) {
    const auto* name = static_cast<const ResourceTypeDescriptor*>(type)->name;
    auto* self = static_cast<Resource*>(receiver);
    auto** output = static_cast<void**>(result);
    calls += std::to_string(self->id) + name + ";";
    *output = std::strcmp(name, self->type) == 0 ? self : nullptr;
    return *output != nullptr;
}
uint8_t __fastcall load_resource(void* receiver, void*, const char* prefix) {
    auto* self = static_cast<Resource*>(receiver);
    CHECK(std::strcmp(prefix, "assets") == 0);
    calls += "L" + std::to_string(self->id) + ";";
    if (replace_on_load) document.resources = replacement;
    return self->result;
}
uint8_t __fastcall unload_resource(void* receiver, void*) {
    auto* self = static_cast<Resource*>(receiver);
    calls += "U" + std::to_string(self->id) + ";";
    document.resources = replacement;
    return self->result;
}
uint8_t __fastcall create(void* receiver, void*, int width, int height) {
    auto* self = static_cast<Resource*>(receiver);
    CHECK(width == 320 && height == 200);
    calls += "C" + std::to_string(self->id) + ";";
    return self->result;
}
int main() {
    std::array<void *, 13> resource_table{};
    resource_table[2] = reinterpret_cast<void *>(query);
    resource_table[10] = reinterpret_cast<void *>(load_resource);
    resource_table[11] = reinterpret_cast<void *>(unload_resource);
    resource_table[12] = reinterpret_cast<void *>(create);
    std::array<void *, 7> document_table{};
    document_table[6] = reinterpret_cast<void *>(kinoko_method_load_act_resources);
    document.vtable = document_table.data();
    document.resource_path.capacity = 15;
    Resource resources[] = {
        {resource_table.data(), 0, 0, ".?AVCActResource2D@@", 1, 0},
        {resource_table.data(), 320, 200, ".?AVCActRenderTarget@@", 2, 1},
        {resource_table.data(), 0, 0, ".?AVCActResourceMesh@@", 3, 1},
        {resource_table.data(), 0, 0, ".?AVCActResourceChip@@", 4, 1},
        {resource_table.data(), 0, 0, "unknown", 5, 1},
    };
    ResourceRecord *slots[5];
    for (int i = 0; i != 5; ++i) slots[i] = reinterpret_cast<ResourceRecord *>(&resources[i]);
    document.resources.begin = slots;
    document.resources.end = slots + 5;
    auto *act = reinterpret_cast<KinokoActDocument *>(&document);
    CHECK(kinoko_act_document_load_resources(act, "assets") == 0);
    CHECK(calls.find("L1;") < calls.find("C2;"));
    CHECK(calls.find("C2;") < calls.find("L3;"));
    CHECK(calls.find("L3;") < calls.find("L4;"));
    CHECK(calls.find("L5;") == std::string::npos);
    CHECK(calls.find("4.?AVCActResource2D@@;4.?AVCActRenderTarget@@;4.?AVCActResourceMesh@@;4.?AVCActResourceChip@@;L4;") != std::string::npos);
    calls.clear();
    resources[0].result = 1;
    replace_on_load = true;
    replacement = {slots, slots + 1, nullptr};
    CHECK(kinoko_act_document_load_resources(act, nullptr) == 1);
    CHECK(calls == "1.?AVCActResource2D@@;L1;");
    document.resources.end = slots;
    calls.clear();
    CHECK(kinoko_act_document_load_resources(act, nullptr) == 1 && calls.empty());
    document.resources.end = slots + 5;
    replacement = {};
    CHECK(kinoko_act_document_load_resources(act, nullptr) == 1);
    CHECK(calls == "1.?AVCActResource2D@@;L1;");
    calls.clear();
    ResourceRecord* moved[] = {slots[0], slots[3]};
    replacement = {moved, moved + 2, nullptr};
    document.resources = {slots, slots + 5, nullptr};
    CHECK(kinoko_act_document_load_resources(act, nullptr) == 1);
    CHECK(calls.find("L4;") != std::string::npos && calls.find("C2;") == std::string::npos);
    calls.clear();
    replacement = {};
    CHECK(kinoko_method_suspend_act_resources(act, nullptr) == 1);
    CHECK(calls == "1.?AVCActResource2D@@;U1;");
    CHECK(!kinoko_method_suspend_act_resources(act, nullptr));
    calls.clear();
    document.resources = {slots, slots + 2, nullptr};
    CHECK(kinoko_method_resume_act_resources(act, nullptr) == 1);
    CHECK(calls == "1.?AVCActResource2D@@;L1;");
    calls.clear();
    replace_on_load = false;
    document.resources = {slots + 1, slots, nullptr};
    CHECK(!kinoko_act_document_load_resources(act, nullptr) && calls.empty());
    ResourceRecord* with_gap[] = {nullptr, slots[0]};
    document.resources = {with_gap, with_gap + 2, nullptr};
    CHECK(!kinoko_act_document_load_resources(act, nullptr));
    CHECK(calls == "1.?AVCActResource2D@@;L1;");
    kinoko::legacy::StringView(&document.resource_path).destroy();
    std::puts("PASS: resource virtual dispatch, query order, prefix reuse, accumulated failure and callback end reload");
}
