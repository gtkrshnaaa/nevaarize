# Standard Library: `json`

The `json` module implements strict RFC 8259 parsing, token scanning, deterministic serialization, validation, RFC 6901 pointer lookup, and RFC 7396 merge patching for JSON payloads.

```nva
import stdlib json as json
```

## Parser Contract

- Input must be valid UTF-8. Payload size is unlimited by default and can be capped with `NEVAARIZE_JSON_MAX_BYTES`.
- Maximum nesting depth defaults to 512 and can be configured with `NEVAARIZE_JSON_MAX_DEPTH` (`0` means unlimited).
- Escapes support `\"`, `\\`, `\/`, `\b`, `\f`, `\n`, `\r`, `\t`, and `\uXXXX` including UTF-16 surrogate pairs.
- Raw control characters in strings, leading-zero numbers, trailing commas, trailing data, NaN, and Infinity are rejected.
- On parse failure, `ParseJSONString` returns `nil` and `LastError` contains a stable message with byte offset.
- Duplicate object keys use last-write-wins semantics.

## Function Reference

- `ParseJSON(filePath)`: Reads and parses a JSON file into native maps, arrays, strings, numbers, booleans, and nil.
- `ParseJSONString(jsonText)`: Strictly parses an in-memory JSON string.
- `Stringify(value)`: Serializes native values into deterministic JSON with sorted map keys, complete escaping, and finite number formatting.
- `StringifyCompact(value)`: Serializes native values into deterministic compact RFC 8259 JSON with no spaces after `:` or `,`.
- `StringifyPretty(value [, indent])`: Serializes native values into indented pretty-printed JSON (default indent `2` spaces, clamped to `0..8`).
- `IsValid(jsonText)`: Returns `1` when the input is valid JSON, otherwise `0` and records the error.
- `LastError()`: Returns the last parse or pointer error description including byte offset.
- `PointerGet(document, pointer)`: Resolves an RFC 6901 JSON Pointer against a native JSON value. An empty pointer returns `document`; non-empty pointers must start with `/`. Object tokens are exact map keys with `~1` decoded to `/` and `~0` decoded to `~` in a single left-to-right pass. Array tokens are canonical decimal indexes (`0` or non-zero digits with no leading zeros); `-` is rejected because it never references an existing element. Malformed pointers, non-string pointers, missing paths, scalar descent, invalid escapes, out-of-range indexes, and leading-zero indexes return `nil` and set `LastError`; any successful lookup clears `LastError`, including lookups whose selected value is `null`.
- `MergePatch(target, patch)`: Applies an RFC 7396 JSON Merge Patch and returns a new value without mutating either input. Patch objects recursively merge into target objects, `null` patch members remove matching keys, and non-object patches replace the target. Non-object targets are treated as empty objects when the patch is an object. Non-string patch object keys, cyclic containers, and values exceeding `NEVAARIZE_JSON_MAX_DEPTH` raise catchable runtime errors. Target and patch containers are cloned so merged results and retained inputs remain independent.
- `ScanToken(jsonText, offset)`: Scans one JSON token starting at `offset` and returns a map with `type`, `start`, `end`, `next`, `value`, and optional `error`. Types include punctuation literals, `string`, `number`, `true`, `false`, `null`, `eof`, `incomplete`, and `invalid`. Tokens that need more input at a chunk boundary are reported as `incomplete`.
- `Tokenize(jsonText)`: Tokenizes a complete JSON document into an array of token maps without a trailing EOF token.
- `StreamCreate()`: Creates a stateful incremental JSON stream parser handle.
- `StreamFree(handle)`: Releases a stream parser handle.
- `StreamReset(handle)`: Clears buffer, token count, and parser state for reuse.
- `StreamFeed(handle, chunk)`: Appends one chunk and scans only new complete tokens. Returns `1` when a complete root value is ready, `0` when more input is required, and `-1` on invalid input, trailing data, or size limit overflow.
- `StreamFinish(handle)`: Feeds whitespace to complete scalar roots such as terminal numbers.
- `StreamStatus(handle)`: Returns `1` complete, `0` incomplete, or `-1` failed or invalid handle.
- `StreamTokenCount(handle)`: Returns the number of complete tokens scanned across all chunks.
- `StreamError(handle)`: Returns the parser error with byte offset or an empty string.
- `StreamValue(handle)`: Parses and returns the root value once status is complete; returns `nil` otherwise.

### Streaming Example

```nva
import stdlib json as j

parser = j.StreamCreate()
incomplete = j.StreamFeed(parser, "{\"items\": [1, 2")
complete = j.StreamFeed(parser, ", 3]}")
value = j.StreamValue(parser)
j.StreamFree(parser)
```

### Pointer and Merge Patch Example

```nva
import stdlib json as j

config = j.ParseJSONString("{\"service\":{\"name\":\"api\",\"workers\":4}}")
name = j.PointerGet(config, "/service/name")
if (j.LastError() != "") {
    print("lookup failed:", j.LastError())
}

updated = j.MergePatch(config, j.ParseJSONString("{\"service\":{\"workers\":8,\"legacy\":null}}"))
print(name, j.PointerGet(updated, "/service/workers"))
```

Pointer lookup is read-only and returns the selected native value. Merge Patch always constructs a fresh result for objects and arrays it retains or traverses, so callers can safely keep the original document for versioning or rollback logic.

## Performance Characteristics

- Token scanner returns byte offsets `start`, `end`, and `next` so callers can create zero-copy string views instead of allocating substring values.
- Stateful stream parser retains buffer ownership and reports `incomplete` tokens at chunk boundaries without rescanning completed prefixes.
- Deterministic stringify writes into one pre-reserved output buffer and sorts object keys.

### Usage Example

```nva
import stdlib json as json

payload = "{\"model\": \"LinearClassifier\", \"epochs\": 50, \"accuracy\": 0.98}"
if (json.IsValid(payload) == 1) {
    data = json.ParseJSONString(payload)
    print("Model:", data["model"])
    print("Accuracy:", data["accuracy"])
    print(json.Stringify(data))
} else {
    print("Parse failed:", json.LastError())
}
```
