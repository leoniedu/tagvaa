// Crypto for team sessions (docs/tag_protocol.md): ChaCha20-Poly1305 as in RFC 8439 (CryptoKit's
// ChaChaPoly), HKDF-SHA512 and HMAC-SHA512, X25519, over vendored Monocypher 4.0.2.
// Plain C++ (host-testable).
#pragma once

#include <stddef.h>
#include <stdint.h>

constexpr size_t KEY_SIZE = 32, NONCE_SIZE = 12, TAG_SIZE = 16;

extern const char INFO_OUTING[], INFO_AUTH[], INFO_ADMIN[], INFO_REKEY[], INFO_CLAIM[];

void aeadSeal(uint8_t *ct, uint8_t tag[16], const uint8_t key[32], const uint8_t nonce[12], const uint8_t *ad,
              size_t adLen, const uint8_t *pt, size_t ptLen);
// False on a bad tag; pt is then wiped.
bool aeadOpen(uint8_t *pt, const uint8_t key[32], const uint8_t nonce[12], const uint8_t *ad, size_t adLen,
              const uint8_t *ct, size_t ctLen, const uint8_t tag[16]);

// HKDF-SHA512, empty salt, 32-byte output.
void deriveKey(uint8_t out[32], const uint8_t *ikm, size_t ikmLen, const char *info);

// First 32 bytes of HMAC-SHA512(kAuth, challenge || phoneNonce || role).
void authMac(uint8_t out[32], const uint8_t kAuth[32], const uint8_t challenge[16], const uint8_t phoneNonce[16],
             uint8_t role);
bool authCheck(const uint8_t kAuth[32], const uint8_t challenge[16], const uint8_t phoneNonce[16], uint8_t role,
               const uint8_t mac[32]);

void x25519Public(uint8_t pub[32], const uint8_t secret[32]);
// derive(X25519(tagSecret, phonePub) || tagPub || phonePub, INFO_CLAIM)
void claimKey(uint8_t kClaim[32], const uint8_t tagSecret[32], const uint8_t tagPub[32], const uint8_t phonePub[32]);

// First 16 bytes of SHA-512, for the key store's check.
void sha512Check16(uint8_t out[16], const uint8_t *p, size_t n);

// Zeroes key material in a way the compiler keeps (crypto_wipe).
void wipe(void *p, size_t n);
