#include "kinoko/string_runtime.hpp"
#include "kinoko/string_layout.h"
#include "kinoko/string_font.h"
#include "kinoko/texture_store.h"
#include <algorithm>
#include <new>

namespace {
using kinoko::text::FontAtlas;
using kinoko::text::StringLayout;

FontAtlas* new_page(StringLayout& text, KinokoStringLayout* layout) {
    if (text.atlases.size() == text.atlases.max_size()) return nullptr;
    auto* page = text.append_atlas(kinoko_texture_release);
    kinoko_string_font_configure(&page->renderer, layout);
    page->texture = kinoko_string_font_texture(&page->renderer);
    if (page->texture) return page;

    // A failed handle would keep every subsequent glyph on this unusable page.
    text.atlases.pop_back();
    return nullptr;
}

void rectangle(kinoko::render::QuadState& quad, const FontAtlas& atlas, int32_t width, int32_t height) {
    const auto& texture = kinoko_texture_slots[atlas.texture];
    quad.texture = atlas.texture;
    quad.texture_width = static_cast<float>(texture.width);
    quad.texture_height = static_cast<float>(texture.height);
    quad.source_u_extent = width / quad.texture_width;
    quad.source_v_extent = height / quad.texture_height;
    const float u = atlas.cursor_x / quad.texture_width;
    const float v = atlas.cursor_y / quad.texture_height;
    auto& vertices = quad.vertices;
    vertices[0].u = vertices[2].u = u;
    vertices[0].v = vertices[1].v = v;
    vertices[1].u = vertices[3].u = quad.source_u_extent + u;
    vertices[2].v = vertices[3].v = quad.source_v_extent + v;
    for (auto& vertex : vertices) vertex.color = 0xffffffffu;

    const auto w = static_cast<float>(width);
    const auto h = static_cast<float>(height);
    quad.base_positions = {{{-0.0f, -0.0f, 0.0f}, {w, -0.0f, 0.0f},
                             {-0.0f, h, 0.0f}, {w, h, 0.0f}}};
    quad.positions = quad.base_positions;
}
}

extern "C" int32_t kinoko_string_add_character(KinokoStringLayout* layout, const char* character) try {
    if (!layout || !character) return 0;
    auto& text = *reinterpret_cast<StringLayout*>(layout);
    const auto font_height = text.font_height;
    if (*character == '\t') {
        if (font_height <= 0) return 0;
        const auto tab = int64_t{4} * font_height;
        const auto next = text.cursor_x + tab - text.cursor_x % tab;
        if (next > INT32_MAX) return 0;
        text.cursor_x = static_cast<int32_t>(next);
        return 1;
    }
    if (*character == '\n') {
        const auto next = int64_t{text.cursor_y} + text.line_height;
        if (next < INT32_MIN || next > INT32_MAX) return 0;
        text.cursor_y = static_cast<int32_t>(next);
        text.cursor_x = 0;
        text.line_height = font_height;
        return 1;
    }
    if (text.next_glyph_id == INT32_MAX || text.glyphs.size() == text.glyphs.max_size()) return 0;

    auto* page = text.atlases.empty() ? new_page(text, layout) : text.atlases.back().get();
    while (page) {
        kinoko_string_font_configure(&page->renderer, layout);
        int32_t width = 0, height = 0;
        kinoko_string_font_upload(&page->renderer, page->texture, character, page->cursor_x,
                                  page->cursor_y, &width, &height);
        if (width >= FontAtlas::side || height >= FontAtlas::side) return 0;
        // Another identical empty page cannot make a skipped glyph fit.
        if ((!width || !height) && !page->cursor_x && !page->cursor_y) return 0;
        const auto room_below = FontAtlas::side - page->row_height - page->cursor_y;
        if (page->cursor_x + width >= FontAtlas::side ||
            (!width && page->row_height > 0 && room_below > font_height)) {
            page->cursor_y += page->row_height;
            page->cursor_x = 0;
            page->row_height = 0;
            continue;
        }
        if (page->cursor_y + height >= FontAtlas::side || !height) {
            page = new_page(text, layout);
            continue;
        }

        const auto right = int64_t{text.cursor_x} + width;
        const auto line_height = (std::max)(text.line_height, height);
        const bool wrap = text.wrap_width >= 0 && right >= text.wrap_width;
        const auto next_y = int64_t{text.cursor_y} + (wrap ? line_height : 0);
        if ((!wrap && right > INT32_MAX) || next_y > INT32_MAX || next_y < INT32_MIN) return 0;

        auto& glyph = text.glyphs.emplace_back();
        rectangle(glyph.quad, *page, width, height);
        glyph.x = text.cursor_x;
        glyph.y = text.cursor_y;
        glyph.width = width;
        glyph.height = height;
        glyph.id = text.next_glyph_id++;
        glyph.set_atlas(text.atlases.back());
        page->last_glyph_id = glyph.id;
        page->row_height = (std::max)(page->row_height, height);
        page->cursor_x += width;
        text.cursor_x = wrap ? 0 : static_cast<int32_t>(right);
        text.cursor_y = static_cast<int32_t>(next_y);
        text.line_height = wrap ? font_height : line_height;
        text.maximum_width = (std::max)(text.maximum_width, text.cursor_x);
        return 1;
    }
    return 0;
} catch (const std::bad_alloc&) {
    return 0;
}
