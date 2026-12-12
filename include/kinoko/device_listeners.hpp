#pragma once
#include "kinoko/graphics_runtime.hpp"
#include <algorithm>
#include <cstddef>
#include <new>
#include <vector>

namespace kinoko::graphics {
// The caller supplies the graphics lock. Registration order and duplicate
// suppression match the original list. Listener objects are borrowed.
class DeviceListeners {
    std::vector<KinokoDeviceListener*> entries_;
    std::size_t notifying_ = 0;

    void compact() {
        if (!notifying_)
            entries_.erase(std::remove(entries_.begin(), entries_.end(), nullptr), entries_.end());
    }
public:
    void clear() {
        if (notifying_) std::fill(entries_.begin(), entries_.end(), nullptr);
        else entries_.clear();
    }
    int add(KinokoDeviceListener* listener) {
        if (!listener || entries_.size() == entries_.max_size()) return 0;
        if (std::find(entries_.begin(), entries_.end(), listener) != entries_.end()) return 0;
        try {
            entries_.push_back(listener);
        } catch (const std::bad_alloc&) {
            return 0;
        }
        return 1;
    }
    void remove(KinokoDeviceListener* listener) {
        const auto found = std::find(entries_.begin(), entries_.end(), listener);
        if (found == entries_.end()) return;
        *found = nullptr;
        compact();
    }
    void notify(KinokoDeviceEvent event) {
        // Nested callbacks may unregister and destroy any listener. Keep
        // indices stable and defer new registrations to the next notification.
        struct Dispatch {
            DeviceListeners& owner;
            ~Dispatch() { --owner.notifying_; owner.compact(); }
        } dispatch{*this};
        ++notifying_;
        const auto count = entries_.size();
        for (std::size_t i = 0; i < count; ++i) {
            auto* listener = entries_[i];
            if (!listener) continue;
            const auto callback = event == KINOKO_DEVICE_BEFORE_RESET
                ? listener->before_reset : listener->after_reset;
            if (callback) callback(listener->context);
        }
    }
};
}
