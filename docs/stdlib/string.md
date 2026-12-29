# Standard Library: `string`

The `string` module and built-in string methods provide operations for searching, transforming, slicing, and formatting text strings.

```nva
import stdlib string as str
```

Strings support method-call syntax on instances directly (`strVal.method()`) as well as namespace functions (`str.method(strVal, ...)`).

## Function Reference

- `toUpperCase(str)` / `str.toUpperCase()`: Converts ASCII characters to uppercase.
- `toLowerCase(str)` / `str.toLowerCase()`: Converts ASCII characters to lowercase.
- `trim(str)` / `str.trim()`: Strips leading and trailing whitespace characters.
- `split(str, delimiter)` / `str.split(delim)`: Splits the string into an array of substrings separated by the specified delimiter.
- `replace(str, oldSub, newSub)` / `str.replace(old, new)`: Replaces occurrences of `oldSub` with `newSub`.
- `substring(str, start, length)` / `str.substring(start, length)`: Returns a substring of specified `length` starting at offset `start`.
- `contains(str, substr)` / `str.contains(substr)`: Returns `1` (true) if `substr` exists within `str`, otherwise `0` (false).
- `indexOf(str, substr)` / `str.indexOf(substr)`: Returns the 0-based index of the first occurrence of `substr`, or `-1` if not found.
- `lastIndexOf(str, substr)` / `str.lastIndexOf(substr)`: Returns the 0-based index of the last occurrence of `substr`, or `-1` if not found.
- `count(str, substr)` / `str.count(substr)`: Counts non-overlapping occurrences of `substr` in `str`.
- `replaceFirst(str, oldSub, newSub)` / `str.replaceFirst(old, new)`: Replaces only the first occurrence of `oldSub` with `newSub`.
- `replaceLast(str, oldSub, newSub)` / `str.replaceLast(old, new)`: Replaces only the last occurrence of `oldSub` with `newSub`.
- `startsWith(str, prefix)` / `str.startsWith(prefix)`: Returns `1` if string begins with `prefix`, else `0`.
- `endsWith(str, suffix)` / `str.endsWith(suffix)`: Returns `1` if string ends with `suffix`, else `0`.
- `length(str)` / `str.length()`: Returns the number of bytes in the string.
- `byteLength(str)` / `str.byteLength()`: Returns the byte length of the UTF-8 string.
- `join(array, delimiter)` / `array.join(delimiter)`: Joins string or integer elements with a delimiter using a single reserved output allocation.
- `splitJoin(text, splitDelimiter, joinDelimiter)` / `text.splitJoin(splitDelimiter, joinDelimiter)`: Streams split and join over contiguous bytes without intermediate token allocations.
- `repeat(str, count)` / `str.repeat(count)`: Repeats a string until available memory is exhausted; length overflow raises a catchable runtime error.
- `isValidUtf8(str)` / `str.isValidUtf8()`: Returns `1` for strict valid UTF-8, otherwise `0`.
- `charAt(str, index)` / `str.charAt(index)`: Returns the one-byte string at index or an empty string.
- `charCodeAt(str, index)` / `str.charCodeAt(index)`: Returns the unsigned byte value at index or `-1`.
- `codePointCount(str)` / `str.codePointCount()`: Counts UTF-8 code points; invalid bytes count as one unit.
- `codePointAt(str, byteOffset)` / `str.codePointAt(byteOffset)`: Decodes the Unicode code point starting at a byte offset or returns `-1`.
- `fromCodePoint(codePoint)` / `FromCodePoint(codePoint)`: Encodes a valid Unicode scalar value as UTF-8. Surrogates and out-of-range values raise a catchable runtime error.
- Instance methods are available directly on string values, for example `text.trim()`, `text.split(",")`, and `text.replace("a", "b")`.

### Zero-Copy Views

- `viewRoot(text)` / `ViewRoot(text)`: Creates a root view handle with one shared immutable backing buffer.
- `viewSlice(viewHandle, start, length)` / `ViewSlice(...)`: Creates a nested view sharing the same backing buffer with zero copy. Rejects out-of-range bounds with `-1`.
- `viewLength(viewHandle)` / `viewLength`: Returns byte length or `-1`.
- `viewByteAt(viewHandle, index)` / `ViewByteAt`: Returns byte `0..255` or `-1`.
- `viewToString(viewHandle)` / `ViewToString`: Materializes a copy only when a string value is needed.
- `viewFree(viewHandle)` / `ViewFree`: Releases one handle; other handles sharing the backing buffer remain valid.
- `viewActiveCount()` / `ViewActiveCount`: Returns live view handle count.

Views are safe across parent or sibling release because backing storage uses shared ownership.

### Performance Notes

- `split` and `replace` use bounded byte scanning without repeatedly erasing prefixes.
- `contains`, `indexOf`, `startsWith`, and `endsWith` scan direct string buffers without temporary copies.
- Repeated concatenation in hot paths should use `stdlib buffer` builders with reserved capacity rather than immutable string `+` loops.

### String Manipulation Example

```nva
import stdlib string as str

greeting = "  Hello, Nevaarize World!  "
cleaned = greeting.trim()
upper = cleaned.toUpperCase()
words = cleaned.split(" ")

print("Length:", cleaned.length())
print("Uppercase:", upper)
print("First word:", words[0])
```
