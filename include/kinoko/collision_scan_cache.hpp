#pragma once
#include "kinoko/actor_records.hpp"
#include <cstddef>
#include <cstdint>

namespace kinoko::collision {
// Actors have eight persistent scan hints, but maps can register more layers.
// Extra layers use the same zero start as a newly initialized Actor, without
// overwriting the adjacent event-query cache or restricting collision results.
class ActorScanCache final {
    int32_t uncached_ = 0;
    int32_t* value_ = &uncached_;
public:
    ActorScanCache(const actor::ActorView& receiver, int32_t layer_index) {
        constexpr auto capacity = sizeof(actor::ActorRecord::collision_scan_cache) / sizeof(int32_t);
        if (layer_index >= 0 && static_cast<std::size_t>(layer_index) < capacity)
            value_ = reinterpret_cast<int32_t*>(receiver.bytes(&actor::ActorRecord::collision_scan_cache) +
                static_cast<std::size_t>(layer_index) * sizeof(int32_t));
    }
    ActorScanCache(const ActorScanCache&) = delete;
    ActorScanCache& operator=(const ActorScanCache&) = delete;
    int32_t* data() { return value_; }
};
}
