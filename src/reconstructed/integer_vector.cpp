#include "kinoko/integer_vector.h"
#include "kinoko/memory_access.hpp"
#include <new>
#include <vector>
struct KinokoIntegerVectorStorage { std::vector<int32_t> values; };
extern "C" void kinoko_integer_vector_construct(KinokoIntegerVector* slot) {
    slot->owner = kinoko::memory::allocate_container<KinokoIntegerVectorStorage>();
}
extern "C" void kinoko_integer_vector_destroy(KinokoIntegerVector* slot) { delete slot->owner;slot->owner=nullptr; }
extern "C" void kinoko_integer_vector_clear(KinokoIntegerVector* slot) { if(slot->owner) slot->owner->values.clear(); }
extern "C" uint32_t kinoko_integer_vector_size(const KinokoIntegerVector* slot) {
    return slot->owner?static_cast<uint32_t>(slot->owner->values.size()):0;
}
extern "C" const int32_t* kinoko_integer_vector_data(const KinokoIntegerVector* slot) {
    return slot->owner?slot->owner->values.data():nullptr;
}
extern "C" int32_t kinoko_integer_vector_append(KinokoIntegerVector* slot,int32_t value) try {
    // Catch where C++ allocates: /EHsc callers assume C ABI entries do not throw.
    if(!slot->owner) slot->owner=new KinokoIntegerVectorStorage;
    slot->owner->values.push_back(value);
    return 1;
} catch(const std::bad_alloc&) {
    return 0;
}
