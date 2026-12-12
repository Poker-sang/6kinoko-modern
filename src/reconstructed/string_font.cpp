#include "kinoko/graphics_lock.hpp"
#include "kinoko/graphics_device.h"
#include "kinoko/string_font.h"
#include "kinoko/texture_store.h"
#include "kinoko/com_owner.hpp"
#include "kinoko/runtime_util.hpp"
#include "kinoko/runtime_paths.h"
#include <cmath>
#include <stdexcept>
#include <string>
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#include "kinoko/graphics_api.hpp"
#include <algorithm>
#include <cstring>
#include <vector>

namespace {
using Renderer=kinoko::text::FontRenderer;
using kinoko::graphics::Lock;
using kinoko::graphics::failed;
struct FontData {
    std::vector<unsigned char> bytes = kinoko::runtime::read_staged_file("fonts/NotoSansCJKjp-Regular.otf");
    stbtt_fontinfo font{};
    FontData() {
        if(!stbtt_InitFont(&font,bytes.data(),0))throw std::runtime_error("Invalid staged font: NotoSansCJKjp-Regular.otf");
    }
};
const stbtt_fontinfo& font(){static const FontData data;return data.font;}
struct FontSession {
    Renderer* r;
    explicit FontSession(Renderer* value):r(value) {
        int ascent,descent,gap;stbtt_GetFontVMetrics(&font(),&ascent,&descent,&gap);
        r->ascent=static_cast<int32_t>(std::ceil(ascent*stbtt_ScaleForPixelHeight(&font(),float(std::max(1,r->font_height)))));
        r->cursor_x=int32_t(r->edge)+r->margin_left;r->cursor_y=int32_t(r->edge)+r->margin_top;
        r->gradient=r->bitmap;r->clear_pixels();
    }
    ~FontSession() {
        r->output = r->destination = nullptr;
        r->clear_pixels();
    }
};
void glyph(Renderer* r,uint32_t character,int32_t& width,int32_t& height) {
    const auto& f=font();const float scale=stbtt_ScaleForPixelHeight(&f,float(std::max(1,r->font_height)));
    const int index=stbtt_FindGlyphIndex(&f,static_cast<int>(character));
    int x0,y0,x1,y1,advance,bearing;
    stbtt_GetGlyphBitmapBox(&f,index,scale,scale,&x0,&y0,&x1,&y1);
    stbtt_GetGlyphHMetrics(&f,index,&advance,&bearing);
    const int bw=x1-x0,bh=y1-y0;
    const int bold=r->font_weight>=600?1:0;
    const int slant=r->italic?(bh+3)/4:0;
    const int advance_pixels=static_cast<int>(std::lround(advance*scale));
    const int right=bw && bh ? x1+bold+slant : advance_pixels;
    int max_x=r->cursor_x+right;
    if(max_x>r->bound_width && r->wrap){r->cursor_x=r->margin_left+r->edge;r->cursor_y+=r->font_height+r->line_space;max_x=r->cursor_x+right;}
    const int max_y=r->cursor_y+r->ascent+y1;
    if(max_y>=r->bound_height || max_x>r->bound_width)return;
    if(bw>0 && bh>0){
        std::vector<unsigned char> bitmap(size_t(bw)*bh);
        stbtt_MakeGlyphBitmap(&f,bitmap.data(),bw,bh,bw,scale,scale,index);
        for(int y=0;y<bh;++y){
            const int dy=r->cursor_y+r->ascent+y0+y;
            if(dy<0||dy>=r->bound_height)continue;
            const uint32_t rgb=r->gradient?r->gradient[std::max(0,r->ascent+y0+y)]:r->color;
            for(int x=0;x<bw;++x){
                const int dx=r->cursor_x+x0+x+(r->italic?(bh-1-y)/4:0);
                for(int b=0;b<=bold;++b){
                    if(dx+b<0||dx+b>=r->bound_width)continue;
                    auto& pixel=r->output[size_t(dy)*r->stride+dx+b];
                    const auto alpha=std::max(pixel>>24,uint32_t(bitmap[size_t(y)*bw+x]));
                    pixel=(rgb&0xffffffu)|(alpha<<24);
                }
            }
        }
    }
    r->cursor_x+=advance_pixels+r->character_space;
    width=std::max(width,max_x);height=std::max(height,max_y);
}
void outline(Renderer* r,const uint32_t* source,uint32_t* destination) {
    const int32_t stride=r->stride;
    for(int32_t y=1;y<r->bound_height-1;++y)
        for(int32_t x=1;x<r->bound_width-1;++x) {
            const int32_t i=y*stride+x;
            const uint32_t pixel=source[i],alpha=pixel>>24;
            if(alpha) {
                const uint32_t factor=(std::min)(alpha+33,256u);
                destination[i]=0xff000000u|
                    (((factor*((pixel>>16)&255))>>8)<<16)|
                    (((factor*((pixel>>8)&255))>>8)<<8)|((factor*(pixel&255))>>8);
            } else {
                const uint32_t a=(std::max)({source[i-1]>>24,source[i+1]>>24,
                                            source[i-stride]>>24,source[i+stride]>>24});
                destination[i]=(destination[i]&0x00ffffffu)|(a<<24);
            }
        }
}

kinoko::text::GlyphExtent rasterize(Renderer* r, const char* character, uint32_t* pixels) {
    const bool edge = r->edge != 0;
    std::vector<uint32_t> temporary;
    if (edge) temporary.resize(size_t(r->stride) * r->bound_height);
    FontSession session(r);
    r->destination = pixels;
    r->output = edge ? temporary.data() : pixels;
    // Empty input and skipped markup retain their transparent outline cell.
    kinoko::text::GlyphExtent extent{edge, edge};
    if (character && *character && *character != '<') {
        int32_t w = 0, h = 0;
        glyph(r, kinoko::text::codepoint(character), w, h);
        extent = kinoko::text::atlas_glyph_extent(w, h, edge, r->bound_width, r->bound_height);
    }
    if (edge && extent.width && extent.height) outline(r, r->output, r->destination);
    return extent;
}
}

extern "C" int32_t kinoko_string_font_texture(Renderer* r) {
    constexpr int size = kinoko::text::FontAtlas::side;
    kinoko::ComOwner<kinoko::graphics::Texture> texture;
    try {
        r->bound_height = r->bound_width = r->stride = size;
        FontSession session(r);
        Lock lock;
        if (failed(kinoko::graphics::create_texture(kinoko_graphics.device, size, size, 1, 0,
            kinoko::graphics::format_a8r8g8b8, kinoko::graphics::pool_managed, texture.put()))) return 0;
        kinoko::graphics::MappedPixels rect{};
        if (failed(texture->LockRect(0, &rect, nullptr, 0))) return 0;
        std::memset(rect.pBits, 0, size_t(rect.Pitch) * size);
        if (failed(texture->UnlockRect(0))) return 0;
    } catch (const std::exception&) {
        return 0;
    }
    const auto handle = kinoko_texture_register(texture.get(), size, size);
    if (handle) texture.detach();
    return handle;
}

extern "C" void kinoko_string_font_upload(Renderer* r,int32_t handle,const char* character,
                                          int32_t x,int32_t y,int32_t* width,int32_t* height) {
    if (!width || !height) return;
    *width = *height = 0;
    if (handle <= 0 || handle >= KINOKO_TEXTURE_CAPACITY || x < 0 || y < 0) return;
    Lock lock;
    const auto& slot = kinoko_texture_slots[handle];
    if (!slot.texture || uint32_t(x) >= slot.width || uint32_t(y) >= slot.height) return;
    r->bound_height = static_cast<int32_t>(slot.height) - y;
    r->bound_width = static_cast<int32_t>(slot.width) - x;
    r->stride = r->bound_width;
    // Complete all fallible font work before mapping the texture. A failed
    // glyph cannot leave a mapped atlas or publish a partial rectangle.
    try {
        std::vector<uint32_t> pixels(size_t(r->stride) * r->bound_height);
        const auto extent = rasterize(r, character, pixels.data());
        if (!extent.width || !extent.height) return;
        const kinoko::graphics::PixelRect region{x, y, x + extent.width, y + extent.height};
        kinoko::graphics::MappedPixels rect{};
        if (failed(slot.texture->LockRect(0, &rect, &region, 0))) return;
        for (int32_t row = 0; row < extent.height; ++row) {
            std::memcpy(static_cast<unsigned char*>(rect.pBits) + size_t(row) * rect.Pitch,
                        pixels.data() + size_t(row) * r->stride, size_t(extent.width) * sizeof(uint32_t));
        }
        if (failed(slot.texture->UnlockRect(0))) return;
        *width = extent.width;
        *height = extent.height;
    } catch (const std::exception&) {
        return;
    }
}

