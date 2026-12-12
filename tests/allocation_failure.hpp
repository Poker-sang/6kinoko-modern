#pragma once

namespace kinoko::test {
// A negative count disables injection. Zero fails the next scalar new on this
// thread only, so another worker cannot consume a failure meant for this one.
extern thread_local int allocations_before_failure;
}
