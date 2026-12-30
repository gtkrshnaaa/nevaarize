# Standard Library: `edit`

```nva
import stdlib edit as ed
```

Atomic surgical source file editing with permission preservation, CRLF/LF retention, uniqueness guards, bounded regex replacement, numbered line reads, and unified diff output.

## Result Map

Mutation and preview methods return a map with:

- `ok` (`bool`): `true` on success, `false` on missing target, ambiguity, invalid line range, or I/O error.
- `changed` (`bool`): `true` when content changed.
- `count` (`int`): match count or affected line count.
- `diff` (`string`): unified diff with 3 lines of context (empty when unchanged).
- `error` (`string`): error detail when `ok` is `false`.

## Methods

- `replaceExact(path, target, replacement)`: Atomically replaces all literal occurrences of `target`. Fails if `target` is empty or absent.
- `replaceUnique(path, target, replacement)`: Atomically replaces `target` only when it matches **exactly once**. Fails on `0` or `>1` matches to prevent ambiguous refactors.
- `replaceFirst(path, target, replacement)`: Atomically replaces only the first occurrence.
- `replaceLast(path, target, replacement)`: Atomically replaces only the last occurrence.
- `replaceNth(path, target, replacement, n)`: Atomically replaces the 1-indexed `n`-th occurrence (`-1` for last). Fails if out of range.
- `replaceInRange(path, startLine, endLine, target, replacement)`: Scoped literal replace strictly within 1-indexed inclusive lines `startLine..endLine`.
- `replaceBatch(path, targets, replacements)`: All-or-nothing atomic multi-edit applied sequentially in one write and one unified diff. Fails without touching disk if any target is missing. (Because pairs run sequentially, swapping `["a","b"] -> ["b","c"]` turns both into `"c"`; use a temporary placeholder for simultaneous swaps.)
- `previewReplace(path, target, replacement)`: Dry-run replacement returning match count and unified diff without modifying disk.
- `replaceRegex(path, pattern, replacement)`: Atomically replaces all non-overlapping matches using the bounded `regex` engine.
- `replaceRange(path, startLine, endLine, replacement)`: Replaces 1-indexed inclusive lines `startLine..endLine`.
- `insertLines(path, afterLine, text)`: Inserts lines after 1-indexed `afterLine` (`0` inserts at top of file).
- `deleteRange(path, startLine, endLine)`: Deletes 1-indexed inclusive lines `startLine..endLine`.
- `countLines(path)`: Returns the line count or `-1` on error.
- `findLines(path, needle)`: Returns an array of `{line, text}` maps for matching lines.
- `findRegexLines(path, pattern)`: Returns an array of `{line, text}` maps matching the bounded regex.
- `readLines(path, startLine, endLine)`: Returns numbered lines (`N: text\n`). `endLine <= 0` reads through EOF.
- `diffText(oldText, newText, label)`: Computes a unified diff between two strings.
- `diffFile(path, newText)`: Computes a unified diff comparing an on-disk file against `newText`.

## Example

```nva
import stdlib edit as ed

preview = ed.previewReplace("main.nva", "oldToken", "newToken")
if (preview["ok"] && preview["count"] == 1) {
    print(preview["diff"])
    res = ed.replaceUnique("main.nva", "oldToken", "newToken")
    print("updated:", res["ok"])
}
```
