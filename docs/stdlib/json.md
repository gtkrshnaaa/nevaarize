# Standard Library: `json`

The `json` module implements strict RFC 8259 parsing, token scanning, deterministic serialization, and validation for JSON payloads.

```nva
import stdlib json as json
```

## Parser Contract

- Input must be valid UTF-8 and at most 64 MiB.
- Maximum nesting depth is 512.
- Escapes support `\"`, `\\`, `\/`, `\b`, `\f`, `\n`, `\r`, `\t`, and `\uXXXX` including UTF-16 surrogate pairs.
- Raw control characters in strings, leading-zero numbers, trailing commas, trailing data, NaN, and Infinity are rejected.
- On parse failure, `ParseJSONString` returns `nil` and `LastError` contains a stable message with byte offset.
- Duplicate object keys use last-write-wins semantics.

## Function Reference

- `ParseJSON(filePath)`: Reads and parses a JSON file into native maps, arrays, strings, numbers, booleans, and nil.
- `ParseJSONString(jsonText)`: Strictly parses an in-memory JSON string.
- `Stringify(value)`: Serializes native values into deterministic compact JSON with sorted map keys, complete escaping, and finite number formatting.
- `IsValid(jsonText)`: Returns `1` when the input is valid JSON, otherwise `0` and records the error.
- `LastError()`: Returns the last parse error description including byte offset.
- `ScanToken(jsonText, offset)`: Scans one JSON token starting at `offset` and returns a map with `type`, `start`, `end`, `next`, `value`, and optional `error`. Types include punctuation literals, `string`, `number`, `true`, `false`, `null`, `eof`, `incomplete`, and `invalid`. Tokens that need more input at a chunk boundary are reported as `incomplete`.
- `Tokenize(jsonText)`: Tokenizes a complete JSON document into an array of token maps without a trailing EOF token.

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
