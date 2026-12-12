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
bool fail_texture = false;
int textures = 0, releases = 0;
void require(bool ok,const char* message) {
    if(!ok) { std::fprintf(stderr,"%s\n",message); std::abort(); }
}
}

extern "C" {
KinokoTextureSlot kinoko_texture_slots[KINOKO_TEXTURE_CAPACITY]{};
void kinoko_string_font_configure(Renderer*,KinokoStringLayout*) {}
int32_t kinoko_string_font_texture(Renderer*) {
    if (fail_texture) return 0;
    auto& slot = kinoko_texture_slots[++textures];
    slot.width = slot.height = 512;
    return textures;
}
int32_t kinoko_texture_release(int32_t handle) {
    require(handle > 0 && handle <= textures && kinoko_texture_slots[handle].width, "release a live texture once");
    kinoko_texture_slots[handle] = {};
    ++releases;
    return 1;
}
void kinoko_string_font_upload(Renderer*,int32_t handle,const char* character,int32_t x,int32_t y,int32_t* w,int32_t* h) {
    require(handle > 0 && handle <= textures && kinoko_texture_slots[handle].width, "only upload to a live texture");
    require(++uploads<=20,"glyph retry failed to advance");
    const bool fits=*character!='<' && x+18<=512 && y+16<512;
    const auto extent=kinoko::text::atlas_glyph_extent(fits?18:0,fits?16:0,
        *character=='D',512-x,512-y);
    *w=extent.width; *h=extent.height;
}
}

void atlas_contract() {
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
    text.cursor_y = INT32_MAX;
    require(!kinoko_string_add_character(layout, "\n") && text.cursor_y == INT32_MAX,
        "a line break cannot wrap the signed cursor");
    text.cursor_y = 0;
    fail_texture = true;
    require(!kinoko_string_add_character(layout, "A") && text.atlases.empty() && text.glyphs.empty() &&
            !uploads && !text.next_glyph_id, "failed initial texture leaves the queue available for retry");
    fail_texture = false;
    require(!kinoko_string_add_character(layout,"<"),"skipped glyph on an empty page returns");
    require(uploads==1 && text.atlases.size()==1,"empty page is tried once");
    require(kinoko_string_add_character(layout,"A")==1 && text.cursor_x==18,"next visible glyph succeeds");
    auto* page = text.atlases.front().get();
    const auto& first = text.glyphs.front();
    require(first.atlas.get() == page && first.quad.texture == page->texture &&
            first.quad.vertices[3].u == 18.0f / 512 && first.quad.vertices[3].v == 16.0f / 512,
        "glyph coordinates use the registered texture dimensions");
    page->cursor_x=510;
    require(kinoko_string_add_character(layout,"B")==1 && page->cursor_y==16 && page->cursor_x==18,
        "horizontal exhaustion retries on the next row");
    page->cursor_y=510;
    fail_texture = true;
    require(!kinoko_string_add_character(layout, "C") && text.atlases.size() == 1 &&
            text.glyphs.size() == 2 && text.next_glyph_id == 2 && page->references == 2 && !releases,
        "a failed second page preserves all prior glyphs and their texture");
    fail_texture = false;
    require(kinoko_string_add_character(layout,"C")==1 && text.atlases.size()==2,
        "vertical exhaustion retries on a new page");
    require(!kinoko_string_add_character(layout,"<") && text.atlases.size()==3,
        "skipped glyph after visible text terminates on the first unused page");
    page = text.atlases.back().get();
    require(kinoko_string_add_character(layout,"D") && page->cursor_x==19 && page->row_height==17,
        "a fitting outlined glyph includes its border");
    page->cursor_x=505;
    require(kinoko_string_add_character(layout,"D") && page->cursor_y==17 && page->cursor_x==19,
        "an outlined glyph too wide to rasterize retries on the next row");
    const auto short_row=kinoko::text::atlas_glyph_extent(18,16,true,18,32);
    const auto short_column=kinoko::text::atlas_glyph_extent(18,16,true,32,16);
    require(!short_row.width && !short_row.height && !short_column.width && !short_column.height,
        "the outline may not extend beyond the mapped texture region");
    text.cursor_x = INT32_MAX - 1;
    const auto count = text.glyphs.size();
    require(!kinoko_string_add_character(layout, "A") && text.cursor_x == INT32_MAX - 1 &&
            text.glyphs.size() == count && page->references == 2,
        "overflow does not publish a glyph or retain another page reference");
    text.wrap_width = 500;
    require(kinoko_string_add_character(layout, "A") && !text.cursor_x && text.cursor_y == 17,
        "a wide intermediate cursor can still wrap to a valid position");
}

int main() {
    atlas_contract();
    require(textures == 3 && releases == textures, "all successful page allocations released once");
    return 0;
}
