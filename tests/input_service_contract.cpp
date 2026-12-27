#include "kinoko/input_service.h"
#include "kinoko/platform.hpp"
#include <SDL3/SDL.h>
#include <cstdio>
#include <algorithm>
extern "C" { unsigned char kinoko_keyboard_state[256]{}; }
static_assert(sizeof(KinokoControllerState)==80 && sizeof(KinokoMouseState)==20);
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"failed: %s\n",#x); return 1; } } while(0)
int main() {
    CHECK(!kinoko_input_initialize());
    CHECK(!kinoko_input_poll());
    CHECK(!kinoko_input_open_keyboard() && !kinoko_input_open_mouse() && !kinoko_input_open_controllers());
    auto& platform=kinoko::platform::host();
    CHECK(platform.open("input service contract",640,480,true));
    CHECK(kinoko_input_initialize());
    CHECK(kinoko_input_open_keyboard() && kinoko_input_open_mouse() && kinoko_input_open_controllers());
    CHECK(kinoko_input_snapshot.controllers);
    CHECK(kinoko_input_snapshot.controller_count>=0 && kinoko_input_snapshot.controller_count<=16);
    CHECK(!kinoko_input_controller_state(-1));
    CHECK(!kinoko_input_controller_state(kinoko_input_snapshot.controller_count));
    // An unfocused window must publish neutral axes, buttons and hats, even
    // while the physical device is active. Removal preserves its slot.
    const int slot = kinoko_input_snapshot.controller_count;
    if (slot < 16) {
        SDL_VirtualJoystickDesc desc{};
        SDL_INIT_INTERFACE(&desc);
        desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.naxes = desc.nbuttons = desc.nhats = 1;
        const auto id = SDL_AttachVirtualJoystick(&desc);
        CHECK(id && platform.pump());
        auto* pad = SDL_OpenJoystick(id);
        CHECK(pad && SDL_SetJoystickVirtualAxis(pad, 0, 32767));
        CHECK(SDL_SetJoystickVirtualButton(pad, 0, true));
        CHECK(SDL_SetJoystickVirtualHat(pad, 0, SDL_HAT_UP));
        CHECK(platform.pump() && kinoko_input_poll());
        const auto* state = kinoko_input_controller_state(slot);
        CHECK(state && !state->axes[0] && !state->buttons[0] && state->pov[0] == UINT32_MAX);
        SDL_CloseJoystick(pad);
        CHECK(SDL_DetachVirtualJoystick(id));
        CHECK(platform.pump() && kinoko_input_poll());
        CHECK(kinoko_input_snapshot.controller_count == slot + 1);
        CHECK(kinoko_input_controller_state(slot) == state && state->pov[0] == UINT32_MAX);
    }
    std::fill_n(kinoko_keyboard_state,256,0x80);
    CHECK(kinoko_input_shutdown());
    CHECK(!kinoko_input_poll());
    for(auto value:kinoko_keyboard_state) CHECK(value==0);
    CHECK(!kinoko_input_snapshot.controllers && !kinoko_input_snapshot.controller_count);
    CHECK(!kinoko_input_open_keyboard() && !kinoko_input_open_mouse());
    CHECK(kinoko_input_initialize()); CHECK(kinoko_input_open_controllers());
    CHECK(kinoko_input_shutdown());
    platform.close();
    return 0;
}
