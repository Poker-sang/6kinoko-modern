#include "kinoko/input_devices.h"
#include "kinoko/input_service.h"
#include "kinoko/runtime_options.hpp"
#include "allocation_failure.hpp"
#include "retained_fixture.hpp"
#include <cstdio>
#include <cstring>
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "input frame line %d\n", __LINE__); return 1; } } while (0)
static int32_t order[8];
static unsigned calls;
extern "C" {
unsigned char kinoko_keyboard_state[256]{};
void kinoko_trace(const char*) {}
void kinoko_trace_i32(const char*, int32_t) {}
void kinoko_trace_squirrel_name(const char*, int32_t) {}
void* kinoko_sqplus_object_assign(void* destination, const void* source) {
    std::memcpy(destination, source, sizeof(KinokoOwnedObjectWords)); return destination;
}
intptr_t __fastcall kinoko_input_device_update(KinokoInputDevice* device, void*) {
    order[calls++] = device->assignment.id;
    return 0;
}
}
static intptr_t __fastcall cluster_update(KinokoInputDevice* device, void*) {
    order[calls++] = 999;
    for (int i = 0; i < 14; ++i) device->state.counts[i] = 70 + i;
    for (int i = 0; i < 4; ++i) device->state.released[i + 2] = static_cast<uint8_t>(i & 1);
    // A key changed in the virtual cluster callback must reach this frame.
    kinoko_keyboard_state[10] = 0x80;
    return 0;
}
int main() {
    KinokoInputManager manager{};
    manager.script_object.type = 0x42;
    // Exercise each allocation in order, including failures after the cluster
    // starts borrowing the device array. Stop at the first complete setup.
    for (int budget = 0; budget < 64; ++budget) {
        kinoko::test::allocations_before_failure = budget;
        const bool ready = kinoko_input_manager_construct_devices(&manager, 2) != 0;
        kinoko::test::allocations_before_failure = -1;
        if (ready) break;
        CHECK(!manager.devices && !manager.cluster.devices && !manager.keys.keys);
    }
    CHECK(manager.script_object.type == 0x42);
    CHECK(kinoko_input_devices_size(&manager) == 2);
    CHECK(kinoko_input_cluster_size(&manager.cluster) == 3);
    CHECK(kinoko_input_cluster_at(&manager.cluster, 0) == kinoko_input_devices_at(&manager, 0));
    CHECK(kinoko_input_cluster_at(&manager.cluster, 2) == &manager.keyboard);
    CHECK(manager.keyboard.assignment.id == 255 && manager.keyboard.assignment.up == 200);
    CHECK(manager.keyboard.assignment.buttons[3] == 45 && manager.keyboard.assignment.buttons[6] == 255);
    CHECK(manager.keyboard.assignment.buttons[7] == 0 && kinoko_input_devices_at(&manager, 1)->assignment.buttons[11] == 11);
    CHECK(kinoko_input_keys_size(&manager.keys) == 22);
    CHECK(kinoko_input_keys_at(&manager.keys, 0) == 59 && kinoko_input_keys_at(&manager.keys, 21) == 11);
    const KinokoInputDeviceMethods cluster_methods{kinoko_input_cluster_methods.destroy, cluster_update};
    manager.cluster.device.methods = &cluster_methods;
    kinoko_keyboard_state[11] = kinoko_keyboard_state[2] = 0x80;
    CHECK(kinoko_input_manager_update(&manager) == 1);
    CHECK(calls == 4 && order[0] == 0 && order[1] == 1 && order[2] == 255 && order[3] == 999);
    CHECK(manager.published.x == 70 && manager.published.y == 71);
    for (int i = 0; i < 6; ++i) CHECK(manager.published.buttons[i] == 72 + i);
    for (int i = 0; i < 4; ++i) CHECK(manager.published.released[i] == (i & 1));
    CHECK(manager.published.digits[0] == 1 && manager.published.digits[1] == 1 && manager.published.digits[9] == 1);
    for (int i = 2; i < 9; ++i) CHECK(manager.published.digits[i] == 0);
    CHECK(kinoko_input_manager_update(nullptr) == 0 && calls == 4);
    // Exercise the game-facing save/load path with synthetic data only.
    const auto directory = retained_fixture("input-config");
    std::string path = directory.u8string(), error;
    char program[] = "contract", option[] = "--save-dir";
    char* args[] = {program, option, path.data()};
    CHECK(kinoko::runtime::parse_options(3, args, error));
    kinoko_input_snapshot.controller_count = 2;
    std::memset(kinoko_keyboard_state, 0, sizeof(kinoko_keyboard_state));
    for (int scan : {58, 112, 148, 205}) kinoko_keyboard_state[scan] = 0x80;
    CHECK(kinoko_input_wait_assignment(&manager, -1, 0));
    CHECK(kinoko_input_get_assignment(&manager, -1, 0) == 205);
    auto& first = kinoko_input_devices_at(&manager, 0)->assignment;
    auto& second = kinoko_input_devices_at(&manager, 1)->assignment;
    kinoko_input_set_assignment(&manager, 1, 5, 23);
    CHECK(first.buttons[5] == 23 && second.buttons[5] == 5);
    kinoko_input_save_config(&manager, "bindings.bin");
    CHECK(std::filesystem::file_size(directory / "bindings.bin") == 2 * sizeof(KinokoInputAssignment));
    manager.keyboard.assignment.up = 0;
    first.buttons[5] = 0;
    kinoko_input_load_config(&manager, "bindings.bin");
    CHECK(manager.keyboard.assignment.up == 205 && first.buttons[5] == 23 && second.buttons[5] == 23);

    KinokoInputManager keyboard_only{};
    CHECK(kinoko_input_manager_construct_devices(&keyboard_only, 0));
    CHECK(kinoko_input_cluster_size(&keyboard_only.cluster) == 1);
    CHECK(kinoko_input_cluster_at(&keyboard_only.cluster, 0) == &keyboard_only.keyboard);
    kinoko_input_save_config(&keyboard_only, "keyboard.bin");
    CHECK(std::filesystem::file_size(directory / "keyboard.bin") == sizeof(KinokoInputAssignment));
    kinoko_input_load_config(&manager, "keyboard.bin");
    CHECK(manager.keyboard.assignment.up == 200 && first.buttons[5] == 23 && second.buttons[5] == 23);
    kinoko_input_manager_destroy_devices(&keyboard_only);
    kinoko_input_manager_destroy_devices(&manager);
    CHECK(!manager.devices && !manager.cluster.devices && !manager.keys.keys);
    CHECK(manager.script_object.type == 0x42);
    return 0;
}
