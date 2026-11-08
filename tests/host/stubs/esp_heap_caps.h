#pragma once
#include <cstddef>
extern size_t psramFrom; // The last threshold set
inline void heap_caps_malloc_extmem_enable(size_t limit){ psramFrom = limit; }
