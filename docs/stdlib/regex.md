# Standard Library: `regex`

The `regex` module provides a bounded byte-oriented regular expression engine with explicit step budgets.

```nva
import stdlib regex as rx
```

## Functions

- `rx.IsValid(pattern)`: Returns `1` when the pattern compiles, otherwise `0`.
- `rx.IsMatch(pattern, text)`: Returns `1` when any substring matches, otherwise `0`. Invalid patterns or exhausted step budgets raise a catchable runtime error.
- `rx.FullMatch(pattern, text)`: Returns `1` only when the entire text matches.
- `rx.Find(pattern, text)`: Returns the first matched substring or an empty string.
- `rx.ReplaceAll(pattern, text, replacement)`: Replaces every non-overlapping match. `$0` or `$1` inserts the matched text and `$$` inserts a literal dollar sign.
- `rx.FindAll(pattern, text)`: Returns an array of all non-overlapping matched substrings.
- `rx.Split(pattern, text)`: Splits `text` by every non-overlapping match of `pattern` and returns an array of substrings.

## Syntax and Limits

- Syntax includes literals, `.`, `^`, `$`, character classes `[abc]`, `[a-z]`, `[^...]`, escapes `\d`, `\D`, `\w`, `\W`, `\s`, `\S`, `\n`, `\r`, `\t`, grouping `(...)`, alternation `|`, and quantifiers `*`, `+`, `?`, `{m,n}`, `{m,}`, `{m}` with optional lazy `?`.
- Patterns are limited to 4096 bytes and subjects to 1 MiB. Matching uses deterministic backtracking with a 500000-step budget; pathological patterns fail with `Regex step budget exceeded` instead of unbounded backtracking.
- Replacement output is bounded to 100000 replacements and fails closed on malformed escapes or exhausted work budgets.

## Example

```nva
import stdlib regex as rx

print(rx.IsValid("^a[0-9]+$"))
print(rx.FullMatch("^a[0-9]+$", "a123"))
print(rx.Find("\\d+", "order-42"))
print(rx.ReplaceAll("\\d+", "a1b22", "#"))
```
