#pragma once
#include <stdint.h>
#include "kinoko/font_runtime.hpp"
struct KinokoStringLayout;
#ifdef __cplusplus
extern "C" {
#endif
/* Internal CStringLayout atlas path. Input is one CharNextA character (or
   empty for atlas initialization), not the generic rich-text renderer. */
void kinoko_string_font_configure(kinoko::text::FontRenderer* renderer, KinokoStringLayout* layout);
void kinoko_string_font_rasterize(kinoko::text::FontRenderer* renderer, const char *character,
                                 int32_t *width, int32_t *height);
int32_t kinoko_string_font_texture(kinoko::text::FontRenderer* renderer);
void kinoko_string_font_upload(kinoko::text::FontRenderer* renderer, int32_t handle,
                              const char *character, int32_t x, int32_t y,
                              int32_t *width, int32_t *height);
#ifdef __cplusplus
}

namespace kinoko::text {
struct GlyphExtent { int32_t width, height; };

// A rasterizer reports zero extent when the glyph does not fit this region.
inline GlyphExtent atlas_glyph_extent(int32_t width, int32_t height, bool edge,
                                     int32_t available_width, int32_t available_height) {
    if ((!width && !height) || width > available_width - int(edge) ||
        height > available_height - int(edge)) return {};
    return {width + int(edge), height + int(edge)};
}
}
#endif
