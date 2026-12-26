#ifndef NEVAARIZE_MEMORY_TRIM_HPP
#define NEVAARIZE_MEMORY_TRIM_HPP

#include <cstddef>
#include <cstdint>

extern "C" int malloc_trim(size_t pad) noexcept;

namespace nevaarize {

void trimExecutableCodePages(size_t keepPrefixBytes = 0);

inline void trimHeap() {
    ::malloc_trim(0);
}

} // namespace nevaarize

#endif
