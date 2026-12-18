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
- `SHA512(data)` / `sha512(data)`: Returns the 64-byte raw FIPS 180-4 SHA-512 digest as a binary-safe string.
- `SHA512Hex(data)` / `sha512Hex(data)`: Returns the lowercase 128-character hexadecimal SHA-512 digest.
- `HMACSHA256(key, message)` / `hmacSHA256(key, message)`: Returns the 32-byte raw RFC 2104 HMAC-SHA-256 tag.
- `HMACSHA256Hex(key, message)` / `hmacSHA256Hex(key, message)`: Returns the lowercase hexadecimal HMAC-SHA-256 tag.
- `HMACSHA512(key, message)` / `hmacSHA512(key, message)`: Returns the 64-byte raw RFC 2104 HMAC-SHA-512 tag.
- `HMACSHA512Hex(key, message)` / `hmacSHA512Hex(key, message)`: Returns the lowercase 128-character hexadecimal HMAC-SHA-512 tag.

## Password and Key Derivation

- `PBKDF2HMACSHA256(password, salt, iterations, length)` / `pbkdf2HMACSHA256(...)`: Returns `length` raw derived bytes from RFC 8018 PBKDF2-HMAC-SHA-256.
- `PBKDF2HMACSHA256Hex(password, salt, iterations, length)` / `pbkdf2HMACSHA256Hex(...)`: Returns lowercase hexadecimal derived bytes.
- `PBKDF2HMACSHA512(password, salt, iterations, length)` / `pbkdf2HMACSHA512(...)`: Returns `length` raw derived bytes from RFC 8018 PBKDF2-HMAC-SHA-512.
- `PBKDF2HMACSHA512Hex(password, salt, iterations, length)` / `pbkdf2HMACSHA512Hex(...)`: Returns lowercase hexadecimal derived bytes.
- `HKDFSHA256(ikm, salt, info, length)` / `hkdfSHA256(...)`: Performs RFC 5869 extract-and-expand with HMAC-SHA-256 and returns `length` derived key bytes. Empty salt uses a 32-byte zero salt. Output `length` must be in `0..1024` bytes; negative or oversized lengths raise catchable runtime errors.

`iterations` must be in `1..2000000` and derived `length` in `0..1024` bytes; invalid values raise catchable runtime errors. Derivation is intentionally CPU-bound: apply request rate limiting and offload untrusted password verification to a worker or dedicated adapter so attacker-controlled inputs cannot exhaust HTTP workers.

## Authenticated Encryption

- `ChaCha20Poly1305Encrypt(key, nonce, plaintext, aad)` / `chacha20Poly1305Encrypt(...)`: Encrypts and authenticates with RFC 8439 ChaCha20-Poly1305 AEAD. `key` must be exactly 32 bytes, `nonce` exactly 12 bytes, AAD at most 1 MiB, and `plaintext` at most 16 MiB. Returns raw `ciphertext || 16-byte tag`.
- `ChaCha20Poly1305Decrypt(key, nonce, ciphertextAndTag, aad)` / `chacha20Poly1305Decrypt(...)`: Verifies the 16-byte tag in constant time before decrypting. Requires `ciphertextAndTag` to contain at least 16 bytes and a ciphertext payload at most 16 MiB. Returns the original plaintext or raises a catchable runtime error (`ChaCha20-Poly1305 authentication failed`) for tampering, wrong keys, wrong nonces, or wrong AAD. Malformed key/nonce lengths and oversized inputs also raise catchable argument errors.
- Never reuse a `(key, nonce)` pair with the same key. Generate a fresh random 12-byte nonce using `RandomBytes(12)` per message, or use a strictly monotonic per-key counter with durable uniqueness. AEAD does not replace TLS or key exchange; distribute keys out of band and keep bulk transport behind TLS.

## Encodings and Verification

- `ConstantTimeEqual(a, b)` / `constantTimeEqual(a, b)`: Returns `1` when byte strings match and `0` otherwise, comparing across the maximum length in constant time for content equality. Use it for tokens, MACs, and digests rather than `==`.
- `HexEncode(data)` / `hexEncode(data)`: Lowercase hex encoding.
- `HexDecode(text)` / `hexDecode(text)`: Strict even-length hex decoding; malformed input raises a catchable runtime error.
- `Base64Encode(data)` / `base64Encode(data)`: Standard padded RFC 4648 base64 encoding.
- `Base64Decode(text)` / `base64Decode(text)`: Strict canonical padded base64 decoding; invalid characters, length, padding, or non-zero trailing bits raise a catchable runtime error.
- `Base64UrlEncode(data)` / `base64UrlEncode(data)`: Unpadded RFC 4648 Section 5 base64url encoding using `-` and `_` (suitable for JWT and URL-safe tokens).
- `Base64UrlDecode(text)` / `base64UrlDecode(text)`: Strict canonical unpadded base64url decoding. Rejects padding, `+`, `/`, invalid length, non-zero trailing bits, and non-canonical forms with a catchable runtime error.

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

aeadKey = c.RandomBytes(32)
nonce = c.RandomBytes(12)
sealed = c.ChaCha20Poly1305Encrypt(aeadKey, nonce, "secret payload", "header-aad")
plain = c.ChaCha20Poly1305Decrypt(aeadKey, nonce, sealed, "header-aad")
```

## Scope and Security Notes

This module provides secure randomness, SHA-256, HMAC-SHA-256, PBKDF2-HMAC-SHA-256, RFC 8439 ChaCha20-Poly1305 AEAD, encodings, and constant-time equality. It does not implement TLS, certificate validation, asymmetric signatures/key exchange, or other AEAD suites. Public TLS remains at an audited reverse proxy boundary as documented in `docs/internals/backend-guide.md`. Never substitute home-grown encryption for these primitives; use fresh nonces per message, use PBKDF2 for password derivation, use HMAC for integrity tags, and use `ConstantTimeEqual` or the AEAD decrypt path for secret/tag verification.
