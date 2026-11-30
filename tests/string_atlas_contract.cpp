#include "kinoko/string_font.h"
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
    require(++uploads<=12,"glyph retry failed to advance");
    // A skipped tag or insufficient room both return zero extent.
    if(*character=='<' || x+18>512 || y+16>=512) { *w=*h=0; return; }
    *w=18; *h=16;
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
    text.font_height=16; text.wrap_width=-1;
    auto* layout=reinterpret_cast<KinokoStringLayout*>(&text);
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
    return 0;
}
