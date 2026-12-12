#include "kinoko/input_actions.hpp"
#include "kinoko/input_manager.h"
#include "kinoko/input_service.h"
#include "kinoko/platform.hpp"
#include "kinoko/replay_runtime.hpp"
#include "kinoko/runtime_options.hpp"
#include "kinoko/runtime_paths.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <memory>
#include <string>

namespace {
int key_scan(const std::string& name) {
    auto code=SDL_GetScancodeFromName(name.c_str());
    return code==SDL_SCANCODE_UNKNOWN ? -1:kinoko::platform::legacy_scan(code);
}
std::string bindings_path() {
    if (!kinoko::runtime::options().save_dir.empty())
        return kinoko::runtime::save_path("input-actions.cfg");
    const auto directory = kinoko::runtime::executable_directory(SDL_GetBasePath());
    if (directory.empty()) return {};
    return (directory / "input-actions.cfg").u8string();
}

const kinoko::input::Bindings& bindings() {
    static const auto value=[] {
        auto result = kinoko::input::classic_bindings();
        const auto path = bindings_path();
        SDL_PathInfo info{};
        if (path.empty() || !SDL_GetPathInfo(path.c_str(), &info)) return result;
        size_t size = 0;
        std::unique_ptr<void, decltype(&SDL_free)> bytes(SDL_LoadFile(path.c_str(), &size), SDL_free);
        std::string error;
        if (!bytes) error = "Cannot read input-actions.cfg";
        else kinoko::input::parse_bindings(std::string_view(static_cast<char*>(bytes.get()), size), result, error, key_scan);
        if (!error.empty())
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Input bindings",
                (error + "\nUsing original keyconfig.dat bindings for all actions.").c_str(), nullptr);
        return result;
    }();
    return value;
}
}
extern "C" void kinoko_input_actions_update(KinokoInputManager* manager) {
    if(!manager)return;
    using namespace kinoko::input;
    static_assert(Count==19);
    Sample sample;
    sample.x=manager->published.x;sample.y=manager->published.y;
    std::copy_n(manager->published.buttons,6,sample.buttons);
    for(int i=0;i<256;++i)sample.keys[i]=kinoko_input_key_down(i)!=0;
    for(int i=0;i<kinoko_input_snapshot.controller_count;++i)
        for(int b=0;b<32;++b)sample.pad[b]|=kinoko_input_snapshot.controllers[i].buttons[b]!=0;
    Frame frame;
    std::copy_n(manager->actions.held,Count,frame.held);
    advance(bindings(),sample,frame);
    kinoko_replay_input(manager,frame);
    publish(frame,manager->actions);
}
