#include "kinoko/animation_storage.h"
#include "kinoko/actor_records.hpp"
#include "kinoko/memory_access.hpp"
#include "kinoko/integer_vector.h"
#include <cstdlib>
#include <list>
#include <map>
#include <vector>
#include <memory>
#include <new>

struct KinokoAnimationLookup { std::map<int32_t, KinokoAnimation*> values; };

namespace {
using namespace kinoko::actor;
using kinoko::native::RecordView;
struct Animation {
    AnimationRecord record{};
    std::vector<FrameRecord> frames;
    explicit Animation(uint32_t count):frames(count) {
        record.frames_begin=reinterpret_cast<KinokoAnimationFrame *>(frames.data());
        record.frames_end=count?reinterpret_cast<KinokoAnimationFrame *>(frames.data()+count):record.frames_begin;
        record.frames_capacity=record.frames_end;
    }
    ~Animation() {
        // Each appearance belongs to one frame. Aliases and linked takes
        // never recursively destroy one another.
        for(auto &frame:frames) std::free(frame.owned_payload);
    }
};
static_assert(offsetof(Animation,record)==0);
using Animations=std::list<std::unique_ptr<Animation>>;
struct ListStorage { Animations *owner; uint32_t count; };
static_assert(sizeof(ListStorage)==sizeof(ListIndex));
using ListView=RecordView<ListStorage>;
ListView view(void* list) { return ListView(list); }
void bind_animation(KinokoActorManager *manager,int32_t take,KinokoAnimation *animation) {
    const auto index=ManagerView(manager).view(&ManagerPrefix::animation_lookup);
    auto* owner=index.get(&AnimationIndex::owner);
    if (!owner) {
        owner=new KinokoAnimationLookup; index.set(&AnimationIndex::owner,owner);
    }
    // Nodes own only borrowed animation pointers. The animation list owns data.
    owner->values[take]=animation;
    index.set(&AnimationIndex::count,static_cast<int32_t>(owner->values.size()));
}
}
extern "C" int32_t kinoko_animation_manager_adopt(KinokoActorManager *manager,int32_t take,KinokoAnimation *animation) try {
    const ListView list(ManagerView(manager).bytes(&ManagerPrefix::animations));
    auto *owner=list.get(&ListStorage::owner);
    if (!owner) {
        owner=new Animations;
        list.set(&ListStorage::owner,owner);
    }
    // Reserve ownership before publishing a borrowed pointer in the take index.
    owner->emplace_back();
    try {
        if (take != -2) bind_animation(manager, take, animation);
    } catch (...) {
        owner->pop_back();
        throw;
    }
    owner->back().reset(reinterpret_cast<Animation *>(animation));
    list.set(&ListStorage::count,static_cast<uint32_t>(owner->size()));
    return 1;
} catch(const std::bad_alloc&) {
    return 0;
}
extern "C" KinokoAnimation *kinoko_animation_allocate(uint32_t count) try {
    return reinterpret_cast<KinokoAnimation *>(new Animation(count));
} catch(const std::bad_alloc&) {
    return nullptr;
}
extern "C" void kinoko_animation_release(KinokoAnimation *animation) {
    delete reinterpret_cast<Animation *>(animation);
}
extern "C" void kinoko_animation_lookup_construct(KinokoActorManager* manager) {
    auto* index = kinoko::memory::allocate_container<KinokoAnimationLookup>();
    ManagerView(manager).view(&ManagerPrefix::animation_lookup).set(&AnimationIndex::owner, index);
}
extern "C" void kinoko_animation_lookup_clear(KinokoActorManager* manager) {
    const auto index=ManagerView(manager).view(&ManagerPrefix::animation_lookup);
    if(auto* owner=index.get(&AnimationIndex::owner)) owner->values.clear();
    index.set(&AnimationIndex::count,int32_t{0});
}
extern "C" void kinoko_animation_lookup_destroy(KinokoActorManager* manager) {
    const auto index=ManagerView(manager).view(&ManagerPrefix::animation_lookup);
    delete index.get(&AnimationIndex::owner);
    index.set(&AnimationIndex::owner,static_cast<KinokoAnimationLookup*>(nullptr));
    index.set(&AnimationIndex::count,int32_t{0});
}
extern "C" int32_t kinoko_animation_bind(KinokoActorManager *manager,int32_t take,KinokoAnimation *animation) try {
    bind_animation(manager, take, animation);
    return 1;
} catch(const std::bad_alloc&) {
    return 0;
}
extern "C" KinokoAnimation *kinoko_animation_find(KinokoActorManager *manager,int32_t take) {
    const auto* owner=ManagerView(manager).get(&ManagerPrefix::animation_lookup).owner;
    if (!owner) return nullptr;
    const auto found=owner->values.find(take);
    return found==owner->values.end()?nullptr:found->second;
}
extern "C" int32_t kinoko_animation_add_texture(KinokoActorManager *manager,int32_t handle) {
    return kinoko_integer_vector_append((KinokoIntegerVector*)(ManagerView(manager).bytes(&ManagerPrefix::textures)), handle);
}
// Container entry points receive the owner slot directly.
extern "C" void kinoko_animation_list_construct(void* list) {
    view(list).set(&ListStorage::owner, kinoko::memory::allocate_container<Animations>());
    view(list).set(&ListStorage::count, uint32_t{0});
}
extern "C" void kinoko_animation_list_destroy(void* list) {
    delete view(list).get(&ListStorage::owner);
    view(list).set(&ListStorage::owner,static_cast<Animations *>(nullptr));view(list).set(&ListStorage::count,uint32_t{0});
}
extern "C" int32_t kinoko_clear_animation_list(void* list) {
    if (list) {
        if (auto *owner=view(list).get(&ListStorage::owner)) owner->clear();
        view(list).set(&ListStorage::count,uint32_t{0});
    }
    return 0;
}
