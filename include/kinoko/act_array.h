#pragma once
#include <stdint.h>
#ifdef __cplusplus
#define KINOKO_ACT_ARRAY_MAY_THROW noexcept(false)
extern "C" {
#else
#define KINOKO_ACT_ARRAY_MAY_THROW
#endif
// begin/end are borrowed views; the third word owns an opaque std::vector.
int32_t kinoko_act_array_prepare(void* slot, uint32_t count);
// The C++ document and layer owners unwind on length and allocation failures.
void kinoko_act_array_clone(void* destination, const void* source) KINOKO_ACT_ARRAY_MAY_THROW;
void kinoko_act_array_append(void* slot, void* value) KINOKO_ACT_ARRAY_MAY_THROW;
void kinoko_act_array_destroy(void* slot);
#ifdef __cplusplus
}
#endif
#undef KINOKO_ACT_ARRAY_MAY_THROW
