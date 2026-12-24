#ifndef NEVAARIZE_MEMORY_TRIM_HPP
#define NEVAARIZE_MEMORY_TRIM_HPP

#include <cstddef>

extern "C" int malloc_trim(size_t pad) noexcept;

namespace nevaarize {

inline void trimHeap() {
    ::malloc_trim(0);
}

} // namespace nevaarize

#endif
