#include "kinoko/graphics_api.hpp"
#include "kinoko/com_owner.hpp"
#include "kinoko/act_texture_resource.hpp"
#include "kinoko/critical_section.h"
#include "kinoko/render_target.h"
#include "kinoko/texture_image.h"
#include "kinoko/texture_store.h"
#include <cstring>
#include <mutex>

static std::recursive_mutex graphics_mutex;
extern "C" {
KinokoGraphics kinoko_graphics{};
KinokoRenderer kinoko_renderer{};
KinokoCriticalSection kinoko_graphics_lock{nullptr, &graphics_mutex};
void kinoko_trace_i32(const char*, int32_t) {}
kinoko::graphics::Result kinoko_texture_load_image(const char*, KinokoGraphicsTexture**, uint32_t*, uint32_t*) {
    return kinoko::graphics::error_failure;
}
}

namespace {
using kinoko::act::TextureResource;
int32_t create_target(TextureResource& target, int width, int height) {
    return kinoko_method_create_render_target(reinterpret_cast<KinokoActResource*>(&target), nullptr, width, height);
}

struct RetiringTexture final : kinoko::graphics::Texture {
    TextureResource& next;
    int32_t slot = 0;
    explicit RetiringTexture(TextureResource& target) : Texture(nullptr), next(target) {}
    ~RetiringTexture() override {
        // Final destruction must still see its own slot, without reserving it again.
        if (slot && kinoko_texture_slots[slot].texture == this) create_target(next, 4, 2);
    }
};

int target_lifetime() {
    kinoko_graphics.capabilities.TextureCaps = kinoko::graphics::texture_caps_squareonly;
    TextureResource target, clone;
    kinoko::ComOwner<RetiringTexture> retiring(new RetiringTexture(target));
    const auto slot = kinoko_texture_register(retiring.get(), 1, 1);
    if (!slot) return 15;
    retiring.detach()->slot = slot;
    if (!kinoko_texture_release(slot) || kinoko_texture_slots[slot].texture) return 16;
    const auto first = target.texture;
    if (!first || first == slot || !kinoko_texture_slots[first].texture ||
        kinoko_texture_slots[first].height != 4 || target.height != 2 || target.source_height != 2) return 17;

    // The clone keeps the first target alive even after its visible handle changes.
    if (!kinoko_texture_retain(first)) return 18;
    clone.retained_texture = first;
    clone.borrows_texture = 1;
    if (!create_target(target, 3, 2) || target.texture != slot || !kinoko_texture_slots[first].texture) return 19;
    if (!create_target(clone, 2, 2) || !clone.texture || clone.retained_texture ||
        clone.borrows_texture || kinoko_texture_slots[first].texture) return 20;
    // A failed creation still returns true and publishes zero.
    if (!create_target(target, 0, 0) || target.texture || kinoko_texture_slots[slot].texture) return 21;
    if (!kinoko_texture_release(clone.take_texture_reference())) return 22;
    return 0;
}
}

int main(){
    kinoko::graphics::Texture* raw=nullptr;
    if(kinoko::graphics::failed(kinoko::graphics::create_texture(nullptr,4,2,1,0,kinoko::graphics::format_a8r8g8b8,kinoko::graphics::pool_managed,&raw)))return 1;
    kinoko::ComOwner<kinoko::graphics::Texture> texture(raw);
    kinoko::graphics::MappedPixels rect{};
    if(kinoko::graphics::failed(texture->LockRect(0,&rect,nullptr,0))||rect.Pitch!=16)return 2;
    const uint32_t pixel=0xff123456;std::memcpy(static_cast<unsigned char*>(rect.pBits)+20,&pixel,4);
    if(kinoko::graphics::failed(texture->UnlockRect(0)))return 3;
    kinoko::graphics::PixelRect region{1,1,4,2};if(kinoko::graphics::failed(texture->LockRect(0,&rect,&region,0)))return 4;
    uint32_t observed;std::memcpy(&observed,rect.pBits,4);if(observed!=pixel||rect.Pitch!=16)return 5;
    kinoko::graphics::MappedPixels duplicate{};
    if (kinoko::graphics::succeeded(texture->LockRect(0, &duplicate, nullptr, 0))) return 10;
    const uint32_t next = 0xffabcdef;
    std::memcpy(static_cast<unsigned char*>(rect.pBits) + 4, &next, sizeof(next));
    if (kinoko::graphics::failed(texture->UnlockRect(0))) return 11;
    if (kinoko::graphics::failed(texture->LockRect(0, &rect, nullptr, 0))) return 12;
    const auto* row = static_cast<const unsigned char*>(rect.pBits) + rect.Pitch;
    if (std::memcmp(row + 4, &pixel, sizeof(pixel)) || std::memcmp(row + 8, &next, sizeof(next))) return 13;
    if (kinoko::graphics::failed(texture->UnlockRect(0))) return 14;
    kinoko::ComOwner<kinoko::graphics::Surface> surface;if(kinoko::graphics::failed(texture->GetSurfaceLevel(0,surface.put())))return 6;
    texture.reset();kinoko::graphics::SurfaceDescription desc{};if(kinoko::graphics::failed(surface->GetDesc(&desc))||desc.Width!=4||desc.Height!=2)return 7;
    kinoko::graphics::Buffer buffer(16);void* bytes=nullptr;
    if(kinoko::graphics::failed(buffer.Lock(4,12,&bytes,0))||bytes!=buffer.bytes.data()+4)return 8;
    if(kinoko::graphics::succeeded(buffer.Lock(4,13,&bytes,0)))return 9;
    return target_lifetime();
}
