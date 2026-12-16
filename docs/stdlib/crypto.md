# Standard Library: `crypto`

The `crypto` module provides dependency-free backend security primitives for token generation, message authentication, password derivation, and constant-time verification on Linux x86-64. It is implemented in pure C++26 with no external libraries.

```nva
import stdlib crypto as c
```

## Random Bytes

- `RandomBytes(length)` / `randomBytes(length)`: Returns a binary-safe string of `length` unpredictable bytes from the Linux `getrandom` syscall with `/dev/urandom` fallback. Accepts `0..1048576`; invalid lengths or source failure raise catchable runtime errors.

## Hashing and MACs

- `SHA256(data)` / `sha256(data)`: Returns the 32-byte raw FIPS 180-4 SHA-256 digest as a binary-safe string.
- `SHA256Hex(data)` / `sha256Hex(data)`: Returns the lowercase 64-character hexadecimal SHA-256 digest.
- `HMACSHA256(key, message)` / `hmacSHA256(key, message)`: Returns the 32-byte raw RFC 2104 HMAC-SHA-256 tag.
- `HMACSHA256Hex(key, message)` / `hmacSHA256Hex(key, message)`: Returns the lowercase hexadecimal HMAC tag.

## Password and Key Derivation

- `PBKDF2HMACSHA256(password, salt, iterations, length)` / `pbkdf2HMACSHA256(...)`: Returns `length` raw derived bytes from RFC 8018 PBKDF2-HMAC-SHA-256.
- `PBKDF2HMACSHA256Hex(password, salt, iterations, length)` / `pbkdf2HMACSHA256Hex(...)`: Returns lowercase hexadecimal derived bytes.

`iterations` must be in `1..2000000` and derived `length` in `0..1024` bytes; invalid values raise catchable runtime errors. Derivation is intentionally CPU-bound: apply request rate limiting and offload untrusted password verification to a worker or dedicated adapter so attacker-controlled inputs cannot exhaust HTTP workers.

## Encodings and Verification

- `ConstantTimeEqual(a, b)` / `constantTimeEqual(a, b)`: Returns `1` when byte strings match and `0` otherwise, comparing across the maximum length in constant time for content equality. Use it for tokens, MACs, and digests rather than `==`.
- `HexEncode(data)` / `hexEncode(data)`: Lowercase hex encoding.
- `HexDecode(text)` / `hexDecode(text)`: Strict even-length hex decoding; malformed input raises a catchable runtime error.
- `Base64Encode(data)` / `base64Encode(data)`: Standard padded RFC 4648 base64 encoding.
- `Base64Decode(text)` / `base64Decode(text)`: Strict canonical padded base64 decoding; invalid characters, length, padding, or non-zero trailing bits raise a catchable runtime error.

## Example

```nva
import stdlib crypto as c

token = c.HexEncode(c.RandomBytes(32))
salt = c.RandomBytes(16)
iterations = 210000
hash = c.PBKDF2HMACSHA256Hex("user-password", salt, iterations, 32)
candidate = c.PBKDF2HMACSHA256Hex("user-password", salt, iterations, 32)
if (c.ConstantTimeEqual(hash, candidate) != 1) {
    throw "credential mismatch"
}
mac = c.HMACSHA256Hex(token, "session-payload")
```

## Scope and Security Notes

This module provides hashing, MAC, PBKDF2, encodings, and secure randomness. It does not implement TLS, certificate validation, symmetric encryption/AEAD, or asymmetric signatures. Public TLS remains at an audited reverse proxy boundary as documented in `docs/internals/backend-guide.md`. Never substitute home-grown encryption for the primitives in this module; use PBKDF2 for password derivation, HMAC for integrity/authentication tags, and `ConstantTimeEqual` for secret comparisons.
