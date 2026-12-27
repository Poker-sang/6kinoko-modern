#pragma once
#include "kinoko/input_device.h"
#include "kinoko/owned_script_object.h"
#include "kinoko/input_cluster.h"
#include "kinoko/input_keys.h"
#include "kinoko/input_action_state.h"
typedef struct KinokoInputDeviceStorage KinokoInputDeviceStorage;
typedef struct KinokoInputPublishedState {
    int32_t x, y;
    int32_t buttons[6];
    uint8_t released[4];
    int32_t digits[10];
} KinokoInputPublishedState;
typedef struct KinokoInputManager {
    KinokoOwnedObjectWords script_object;
    KinokoInputDevice keyboard;
    KinokoInputDeviceStorage *devices;
    uint8_t reserved184[12];
    KinokoInputCluster cluster;
    KinokoKeyTracker keys;
    KinokoInputPublishedState published;
    KinokoActionState actions;
} KinokoInputManager;
#ifdef __cplusplus
extern "C" {
#endif
int32_t kinoko_input_manager_construct_devices(KinokoInputManager*, uint32_t controllers);
void kinoko_input_manager_destroy_devices(KinokoInputManager*);
int32_t kinoko_input_manager_update(KinokoInputManager*);
void kinoko_input_actions_update(KinokoInputManager*);
int32_t kinoko_input_save_config(KinokoInputManager*, const char* path);
int32_t kinoko_input_load_config(KinokoInputManager*, const char* path);
int32_t kinoko_input_set_assignment(KinokoInputManager*, int32_t device, int32_t field, int32_t value);
int32_t kinoko_input_wait_assignment(KinokoInputManager*, int32_t device, int32_t field);
int32_t kinoko_input_get_assignment(KinokoInputManager*, int32_t device, int32_t field);
KinokoInputManager *kinoko_input_manager_assign(KinokoInputManager*, const KinokoInputManager*);
#ifdef __cplusplus
}
static_assert(sizeof(KinokoInputPublishedState)==76);
static_assert(offsetof(KinokoInputManager, keyboard)==sizeof(KinokoOwnedObjectWords));
#if INTPTR_MAX == INT32_MAX
static_assert(offsetof(KinokoInputManager,actions)==1512);
static_assert(offsetof(KinokoInputManager,keyboard)==12);
static_assert(offsetof(KinokoInputManager,devices)==180);
static_assert(offsetof(KinokoInputManager,cluster)==196);
static_assert(offsetof(KinokoInputManager,keys)==392);
static_assert(offsetof(KinokoInputManager,published)==1436);
#endif
static_assert(offsetof(KinokoInputPublishedState,released)==32);
static_assert(offsetof(KinokoInputPublishedState,digits)==36);
#endif
