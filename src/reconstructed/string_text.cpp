#include "kinoko/string_runtime.hpp"
#include "kinoko/string_layout.h"
#include "kinoko/text_encoding.hpp"
#include <cstring>
#include <new>

using kinoko::legacy::StringView;
using Layout = kinoko::text::StringLayout;

extern "C" int32_t kinoko_string_push_back(KinokoStringLayout* object, const char* text) {
    if (!object || !text) return 0;
    const auto size = std::strlen(text);
    if (size > StringView::maximum_size) return 0;
    auto& layout = *reinterpret_cast<Layout*>(object);
    return StringView(&layout.pending).append(text, static_cast<uint32_t>(size));
}
extern "C" int32_t kinoko_string_mark_rebuild(KinokoStringLayout* object) {
    reinterpret_cast<Layout*>(object)->rebuild = 1;
    return 1;
}
extern "C" int32_t kinoko_string_clear(KinokoStringLayout* object) {
    auto& layout = *reinterpret_cast<Layout*>(object);
    StringView(&layout.text).clear();
    StringView(&layout.pending).clear();
    layout.cursor_x = 0;
    layout.cursor_y = 0;
    layout.maximum_width = 0;
    layout.line_height = layout.font_height;
    return kinoko_string_mark_rebuild(object);
}
extern "C" int32_t kinoko_string_character_bytes(const char* text) {
    return text && *text ? static_cast<int32_t>(kinoko::text::next(text) - text) : 0;
}
extern "C" int32_t kinoko_string_pop(KinokoStringLayout* object, int32_t count, int32_t front) {
    if (!object || count < 0) return 0;
    if (!count) return 1;
    auto& layout = *reinterpret_cast<Layout*>(object);
    const StringView pending(&layout.pending);
    const char* first = pending.data();
    const char* end = first + pending.length();
    if (front) {
        while (count && !layout.glyphs.empty()) {
            layout.glyphs.pop_front();
            --count;
        }
        // The original front erase stops one byte short. Once a single-byte
        // character is reached every remaining iteration would do nothing.
        const char* keep = first;
        while (count && keep != end && kinoko::text::next(keep, end) - keep == 2) {
            ++keep;
            --count;
        }
        if (keep != first && !pending.assign(pending, static_cast<uint32_t>(keep - first), UINT32_MAX)) return 0;
    } else {
        // Keep a second cursor count characters behind the scan. This finds
        // the suffix boundary in one pass, including embedded zero bytes.
        const char* keep = first;
        for (auto* p = first; p != end; p = kinoko::text::next(p, end)) {
            if (count) --count;
            else keep = kinoko::text::next(keep, end);
        }
        if (keep != end && !pending.assign(pending, 0, static_cast<uint32_t>(keep - first))) return 0;
        while (count && !layout.glyphs.empty()) {
            layout.glyphs.pop_back();
            --count;
        }
    }
    return kinoko_string_prune_atlases(object);
}
extern "C" int32_t kinoko_string_replicate(KinokoStringLayout* object, KinokoStringLayout* source) try {
    if (!object || !source) return 0;
    reinterpret_cast<Layout*>(object)->replicate(*reinterpret_cast<const Layout*>(source));
    return 1;
} catch (const std::bad_alloc&) {
    return 0;
}
