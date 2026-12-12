#include "kinoko/string_runtime.hpp"
#include "kinoko/string_layout.h"
#include "kinoko/text_encoding.hpp"
#include <cstring>

using kinoko::legacy::StringView;
using Layout=kinoko::text::StringLayout;

extern "C" int32_t kinoko_string_push_back(KinokoStringLayout* object,const char* text) {
    if(!text) return 0;
    auto& layout=*reinterpret_cast<Layout*>(object);
    StringView(&layout.pending).append(text,static_cast<uint32_t>(std::strlen(text)));
    return 1;
}
extern "C" int32_t kinoko_string_mark_rebuild(KinokoStringLayout* object) {
    reinterpret_cast<Layout*>(object)->rebuild=1;
    return 1;
}
extern "C" int32_t kinoko_string_clear(KinokoStringLayout* object) {
    auto& layout=*reinterpret_cast<Layout*>(object);
    StringView(&layout.text).assign("",0);
    StringView(&layout.pending).assign("",0);
    layout.cursor_x = 0;
    layout.cursor_y = 0;
    layout.maximum_width = 0;
    layout.line_height = layout.font_height;
    return kinoko_string_mark_rebuild(object);
}
extern "C" int32_t kinoko_string_character_bytes(const char* text) {
    return text && *text?static_cast<int32_t>(kinoko::text::next(text)-text):0;
}
extern "C" int32_t kinoko_string_pop(KinokoStringLayout* object,int32_t count,int32_t front) {
    if(count<0) return 0;
    if(!count) return 1;
    auto& layout=*reinterpret_cast<Layout*>(object);
    StringView pending(&layout.pending);
    while (front && count && !layout.glyphs.empty()) {
        layout.glyphs.pop_front();
        --count;
    }
    while(count && pending.length()) {
        const uint32_t size=pending.length();
        const char* data=pending.data();
        if(front) {
            // 4406AA subtracts one before the erase end iterator. Preserve the
            // original quirk: an ASCII pending character erases zero bytes.
            const uint32_t bytes=static_cast<uint32_t>(kinoko::text::next(data)-data)-1;
            pending.assign(pending,bytes,UINT32_MAX);
        } else {
            const uint32_t bytes=static_cast<uint32_t>(data+size-kinoko::text::previous(data,data+size));
            pending.assign(pending,0,size-bytes);
        }
        --count;
    }
    while (!front && count && !layout.glyphs.empty()) {
        layout.glyphs.pop_back();
        --count;
    }
    return kinoko_string_prune_atlases(object);
}
extern "C" int32_t kinoko_string_replicate(KinokoStringLayout* object,KinokoStringLayout* source) {
    if(!source) return 0;
    reinterpret_cast<Layout*>(object)->replicate(*reinterpret_cast<Layout*>(source));
    return 1;
}
