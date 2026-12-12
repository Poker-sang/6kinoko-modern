#include "kinoko/string_runtime.hpp"
#include "kinoko/string_layout.h"
#include "kinoko/resource_allocation.hpp"
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <type_traits>
using kinoko::text::StringLayout;
using kinoko::legacy::StringView;
extern "C" {
int32_t kinoko_string_layout_type_identity = 0;
const void* kinoko_string_layout_methods() { return &kinoko_string_layout_type_identity; }
}
namespace {
void require(bool condition) { if(!condition) std::abort(); }
int released=0;
int32_t release_texture(int32_t handle) { require(handle==17);++released;return 0; }
struct Throwing {
    const void* methods=nullptr;
    static int attempts,live;
    Throwing() { if(++attempts==3) throw std::bad_alloc();++live; }
    ~Throwing() { --live; }
};
int Throwing::attempts=0;
int Throwing::live=0;

void pending_text() {
    StringLayout text;
    auto* layout = reinterpret_cast<KinokoStringLayout*>(&text);
    const StringView pending(&text.pending), displayed(&text.text);
    text.glyphs.emplace_back();
    require(pending.assign("a\0b\x82\x6c", 5));
    require(kinoko_string_pop(layout, 2, 0));
    require(pending.length() == 2 && !std::memcmp(pending.data(), "a\0", 2) && text.glyphs.size() == 1);
    require(kinoko_string_pop(layout, 3, 0) && !pending.length() && text.glyphs.empty());

    const char two_chars[] = "\x93\xfa\x96\x7b";
    require(pending.assign(two_chars, 4) && kinoko_string_pop(layout, 1, 0));
    require(pending.length() == 2 && !std::memcmp(pending.data(), two_chars, 2));
    pending.clear();

    // Front pops visit live glyphs first. A double-byte lead loses one
    // byte, then the historical single-byte erase no longer advances.
    text.glyphs.emplace_back();
    require(kinoko_string_push_back(layout, "\x82\x6c" "x"));
    require(kinoko_string_pop(layout, 1, 1) && text.glyphs.empty() && pending.length() == 3);
    require(kinoko_string_pop(layout, INT32_MAX, 1) && !std::strcmp(pending.data(), "lx"));
    require(pending.assign("x\x82", 2) && kinoko_string_pop(layout, 1, 0));
    require(pending.length() == 1 && pending.data()[0] == 'x');

    require(displayed.assign("shown", 5) && pending.assign("q\0r", 3));
    text.glyphs.emplace_back();
    text.cursor_x = 14;
    require(kinoko_string_rebuild_queue(layout));
    require(!displayed.length() && !std::strcmp(pending.data(), "shownq") && text.glyphs.empty());
    require(text.rebuild && !text.cursor_x && text.line_height == text.font_height);

    // Simulate a length that cannot be represented by the 24-byte record.
    // The write must be rejected before reading the invalid range.
    text.glyphs.emplace_back();
    text.cursor_x = 23;
    text.text.length = StringView::invalid_size;
    require(!kinoko_string_rebuild_queue(layout));
    require(!kinoko_method_clone_string_layout(layout, nullptr));
    text.text.length = 0;
    require(text.glyphs.size() == 1 && text.cursor_x == 23 && !std::strcmp(pending.data(), "shownq"));
    require(!pending.append("x", StringView::invalid_size) && !pending.assign("y", StringView::invalid_size));
    require(!std::strcmp(pending.data(), "shownq"));
}
}
int main() {
    pending_text();
    static_assert(!std::is_copy_constructible_v<StringLayout>);
    static_assert(sizeof(decltype(StringLayout::layer))==sizeof(void*));
    require(!kinoko::act::allocate_resources<Throwing>(nullptr,4));
    require(Throwing::attempts==3 && Throwing::live==0);
    StringLayout destination;
    {
        StringLayout source;
        require(source.font_height==16 && source.line_space==2 && source.wrap_width==-1);
        auto* first=source.append_atlas(release_texture);
        first->texture=17;
        source.glyphs.emplace_back();
        source.glyphs.back().id=42;
        source.glyphs.back().quad.texture=17;
        source.glyphs.back().set_atlas(source.atlases.front());
        for(int i=0;i<100;++i) source.append_atlas(release_texture);
        require(source.glyphs.front().atlas.get()==first && first->references==1);
        source.atlases.erase(source.atlases.begin()+1);
        require(source.glyphs.front().atlas.get()==first);
        destination.replicate(source);
        require(first->references==2);
        destination.replicate(destination);
        require(first->references==2);
        StringView(&source.text).assign("abc",3);
        StringView(&source.pending).assign("d\0e",3);
        source.scale_x=2;source.alignment=2;source.cursor_x=41;source.next_glyph_id=43;
        StringLayout clone;
        require(clone.copy_state(source));
        require(clone.glyphs.empty() && clone.atlases.empty());
        require(clone.scale_x==2 && clone.alignment==2 && clone.cursor_x==41 && clone.next_glyph_id==43);
        require(StringView(&clone.pending).length()==3 && !std::memcmp(StringView(&clone.pending).data(),"d\0e",3));
        StringView(&source.text).assign("changed",7);
        require(!std::strcmp(StringView(&clone.text).data(),"abc"));
        source.glyphs.clear();source.atlases.clear();
        require(first->references==1 && released==0);
    }
    require(destination.glyphs.front().quad.texture==17 && destination.glyphs.front().id==42);
    destination.glyphs.clear();require(released==1);
    auto* array=kinoko::act::allocate_resources<StringLayout>(nullptr,3);
    require(array);
    array[0].append_atlas(release_texture)->texture=17;
    kinoko::act::destroy_resources(array,3,[](auto&){});
    require(released==2);
    return 0;
}
