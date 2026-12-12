#include "kinoko/string_font.h"
#include "kinoko/string_layout.h"
#include "kinoko/texture_store.h"
#include "kinoko/string_runtime.hpp"
#include <cstdio>
#include <cstdlib>

namespace {
using Layout=kinoko::text::StringLayout;
using Renderer=kinoko::text::FontRenderer;
int uploads=0;
void require(bool ok,const char* message) {
    if(!ok) { std::fprintf(stderr,"%s\n",message); std::abort(); }
}
}

extern "C" {
KinokoTextureSlot kinoko_texture_slots[KINOKO_TEXTURE_CAPACITY]{};
void kinoko_string_font_configure(Renderer*,KinokoStringLayout*) {}
int32_t kinoko_string_font_texture(Renderer*) { return 0; }
void kinoko_string_font_upload(Renderer*,int32_t,const char* character,int32_t x,int32_t y,int32_t* w,int32_t* h) {
    require(++uploads<=20,"glyph retry failed to advance");
    const bool fits=*character!='<' && x+18<=512 && y+16<512;
    const auto extent=kinoko::text::atlas_glyph_extent(fits?18:0,fits?16:0,
        *character=='D',512-x,512-y);
    *w=extent.width; *h=extent.height;
}
uint32_t kinoko_string_atlas_size(KinokoStringLayout* value) {
    return static_cast<uint32_t>(reinterpret_cast<Layout*>(value)->atlases.size());
}
void* kinoko_string_atlas_at(KinokoStringLayout* value,uint32_t i) {
    return reinterpret_cast<Layout*>(value)->atlases.at(i).get();
}
void* kinoko_string_append_atlas(KinokoStringLayout* value) {
    return reinterpret_cast<Layout*>(value)->append_atlas(nullptr);
}
void* kinoko_string_append_glyph(KinokoStringLayout* value) {
    return &reinterpret_cast<Layout*>(value)->glyphs.emplace_back();
}
}

int main() {
    Layout text{};
    auto* layout=reinterpret_cast<KinokoStringLayout*>(&text);
    text.font_height = 0;
    require(!kinoko_string_add_character(layout, "\t") && !text.cursor_x, "zero tab width is rejected");
    text.font_height = 16;
    text.cursor_x = INT32_MAX - 1;
    require(!kinoko_string_add_character(layout, "\t") && text.cursor_x == INT32_MAX - 1,
        "tab overflow preserves the cursor");
    text.cursor_x = 64;
    require(kinoko_string_add_character(layout, "\t") && text.cursor_x == 128,
        "a tab on a column boundary moves to the next stop");
    text.cursor_x = 0;
    text.wrap_width = -1;
    require(!kinoko_string_add_character(layout,"<"),"skipped glyph on an empty page returns");
    require(uploads==1 && kinoko_string_atlas_size(layout)==1,"empty page is tried once");
    require(kinoko_string_add_character(layout,"A")==1 && text.cursor_x==18,"next visible glyph succeeds");
    auto* page=static_cast<kinoko::text::FontAtlas*>(kinoko_string_atlas_at(layout,0));
    page->cursor_x=510;
    require(kinoko_string_add_character(layout,"B")==1 && page->cursor_y==16 && page->cursor_x==18,
        "horizontal exhaustion retries on the next row");
    page->cursor_y=510;
    require(kinoko_string_add_character(layout,"C")==1 && kinoko_string_atlas_size(layout)==2,
        "vertical exhaustion retries on a new page");
    require(!kinoko_string_add_character(layout,"<") && kinoko_string_atlas_size(layout)==3,
        "skipped glyph after visible text terminates on the first unused page");
    page=static_cast<kinoko::text::FontAtlas*>(kinoko_string_atlas_at(layout,2));
    require(kinoko_string_add_character(layout,"D") && page->cursor_x==19 && page->row_height==17,
        "a fitting outlined glyph includes its border");
    page->cursor_x=505;
    require(kinoko_string_add_character(layout,"D") && page->cursor_y==17 && page->cursor_x==19,
        "an outlined glyph too wide to rasterize retries on the next row");
    const auto short_row=kinoko::text::atlas_glyph_extent(18,16,true,18,32);
    const auto short_column=kinoko::text::atlas_glyph_extent(18,16,true,32,16);
    require(!short_row.width && !short_row.height && !short_column.width && !short_column.height,
        "the outline may not extend beyond the mapped texture region");
    return 0;
}
