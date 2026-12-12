#include "kinoko/string_runtime.hpp"
#include "kinoko/resource_allocation.hpp"
#include "kinoko/string_layout.h"
#include <algorithm>
#include <climits>
#include <cstring>
#include <exception>
using kinoko::legacy::StringView;
using Layout=kinoko::text::StringLayout;

extern "C" int32_t kinoko_string_prune_atlases(KinokoStringLayout* receiver) {
    auto& layout=*reinterpret_cast<Layout*>(receiver);
    int32_t minimum=INT_MAX;
    for(const auto& glyph:layout.glyphs) minimum=(std::min)(minimum,glyph.id);
    auto& pages=layout.atlases;
    pages.erase(std::remove_if(pages.begin(),pages.end(),[minimum](const auto& page) {
        return page->last_glyph_id<minimum && page->references<=0;
    }),pages.end());
    return 1;
}

// Keep the displayed text and glyphs until the rebuilt queue is ready.
extern "C" int32_t kinoko_string_rebuild_queue(KinokoStringLayout* receiver) try {
    auto& record = *reinterpret_cast<Layout*>(receiver);
    const StringView text(&record.text), queue(&record.pending);
    if (uint64_t{text.length()} + queue.length() > StringView::maximum_size) return 0;
    std::string pending(text.data(), text.length());
    pending.append(queue.data(), queue.length());
    // The original rebuild stops at the first embedded zero byte.
    if (!queue.assign(pending.data(), static_cast<uint32_t>(std::strlen(pending.c_str())))) return 0;
    text.clear();
    record.rebuild = 1;
    record.cursor_x = 0;
    record.cursor_y = 0;
    record.line_height = record.font_height;
    record.maximum_width = 0;
    record.glyphs.clear();
    return kinoko_string_prune_atlases(receiver);
} catch (const std::exception&) {
    return 0;
}

extern "C" KinokoStringLayout* kinoko_create_string_layout() {
    auto* layout=kinoko::act::allocate_resources<Layout>(kinoko_string_layout_methods());
    if(!layout) return nullptr;
    static constexpr char face[] = "\x82\x6c\x82\x72\x20\x83\x53\x83\x56\x83\x62\x83\x4e";
    if (!StringView(&layout->face).assign(face, sizeof(face) - 1)) {
        kinoko::act::destroy_resources(layout,1,[](auto&){});
        return nullptr;
    }
    return reinterpret_cast<KinokoStringLayout*>(layout);
}
extern "C" KinokoStringLayout* __fastcall kinoko_method_delete_string_layout(KinokoStringLayout* object,void*,unsigned char flags) {
    return reinterpret_cast<KinokoStringLayout*>(kinoko::act::destroy_resources(
        reinterpret_cast<Layout*>(object),flags,[](auto&){}));
}
extern "C" KinokoStringLayout* __fastcall kinoko_method_clone_string_layout(KinokoStringLayout* source,void*) {
    if (!source) return nullptr;
    auto* out=kinoko_create_string_layout();
    if(!out) return nullptr;
    if (!reinterpret_cast<Layout*>(out)->copy_state(*reinterpret_cast<const Layout*>(source))) {
        kinoko_method_delete_string_layout(out,nullptr,1);
        return nullptr;
    }
    return out;
}
extern "C" KinokoStringLayout* __fastcall kinoko_method_destroy_string_layout(KinokoStringLayout* object,void*) {
    return kinoko_method_delete_string_layout(object,nullptr,1);
}
extern "C" int32_t kinoko_string_layout_type_identity;
extern "C" const void* __fastcall kinoko_method_string_layout_type(KinokoStringLayout*,void*) {
    return &kinoko_string_layout_type_identity;
}
