# Standard Library: `time`

The `time` module provides monotonic clock timing, system epoch timestamps, execution sleep, and local date-time access.

```nva
import stdlib time as t
```

## Function Reference

- `t.nanos()` / `t.nano()`: Returns a monotonic `steady_clock` timestamp in nanoseconds. Recommended for elapsed-time measurement.
- `t.micros()`: Returns a monotonic `steady_clock` timestamp in microseconds.
- `t.millis()`: Returns a monotonic `steady_clock` timestamp in milliseconds.
- `t.timestamp()`: Returns the current Unix epoch timestamp in whole seconds from the system clock.
- `t.clock()`: Returns high-resolution clock seconds as a floating-point value for elapsed timing.
- `t.sleep(milliseconds)`: Suspends the current thread for the specified duration in milliseconds. Non-positive values return immediately.
- `t.format(formatString)`: Formats the current local system time using POSIX `strftime` conversion specifiers. When omitted or empty, the default format is `%Y-%m-%d %H:%M:%S`.
- `t.year()`, `t.month()`, `t.day()`, `t.hour()`, `t.minute()`, `t.second()`: Return the corresponding current local calendar fields as integers.

## Timing and Wall-Clock Distinction

Use `t.nanos()` or `t.millis()` for elapsed durations because they are monotonic and unaffected by wall-clock adjustments. Use `t.timestamp()` when a Unix epoch timestamp in seconds is required.

## Benchmarking Example

```nva
import stdlib time as t

start = t.nanos()

total = 0
for (i in Range(0, 1000000)) {
    total = total + i
}

elapsedNs = t.nanos() - start
elapsedMs = elapsedNs / 1000000.0
print("Completed in:", elapsedMs, "ms")
print("Formatted:", t.format("%Y-%m-%d %H:%M:%S"))
```
