#pragma once

namespace kinoko::tas {
// Sampled on the SDL thread. Only rising edges issue commands.
struct WindowShortcuts { bool step, toggle, record; };
void update_window_shortcuts(WindowShortcuts pressed);
}
