#ifndef NEVAARIZE_CODE_LAYOUT_HPP
#define NEVAARIZE_CODE_LAYOUT_HPP

/*
 * Places latency-critical startup and trivial-request paths in a dedicated
 * executable section so the linker clusters them and fault-around does not
 * pull unrelated code pages into the startup resident set.
 */
#if defined(__clang__) || defined(__GNUC__)
#define NEVAARIZE_HOT_CODE __attribute__((section(".text.hot")))
#else
#define NEVAARIZE_HOT_CODE
#endif

#endif
