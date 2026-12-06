#include "tagcrypto.h"

#include <string.h>

#include "monocypher-ed25519.h"
#include "monocypher.h"

const char INFO_OUTING[] = "tagvaa outing v1";
const char INFO_AUTH[] = "tagvaa auth v1";
const char INFO_ADMIN[] = "tagvaa admin v1";
const char INFO_REKEY[] = "tagvaa rekey v1";
const char INFO_CLAIM[] = "tagvaa claim v1";

static void le64(uint8_t out[8], uint64_t v) {
    for (int i = 0; i < 8; i++) out[i] = (uint8_t)(v >> (8 * i));
}

// RFC 8439 2.8: Poly1305 over ad || pad16 || ct || pad16 || le64(adLen) || le64(ctLen),
// keyed by the first 32 bytes of the ChaCha20 block at counter 0.
static void aeadTag(uint8_t tag[16], const uint8_t key[32], const uint8_t nonce[12], const uint8_t *ad, size_t adLen,
                    const uint8_t *ct, size_t ctLen) {
    static const uint8_t zero[16] = {};
    uint8_t polyKey[64];
    crypto_chacha20_ietf(polyKey, nullptr, sizeof polyKey, key, nonce, 0);
    crypto_poly1305_ctx ctx;
    crypto_poly1305_init(&ctx, polyKey);
    crypto_poly1305_update(&ctx, ad, adLen);
    crypto_poly1305_update(&ctx, zero, (16 - adLen % 16) % 16);
    crypto_poly1305_update(&ctx, ct, ctLen);
    crypto_poly1305_update(&ctx, zero, (16 - ctLen % 16) % 16);
    uint8_t lens[16];
    le64(lens, adLen);
    le64(lens + 8, ctLen);
    crypto_poly1305_update(&ctx, lens, sizeof lens);
    crypto_poly1305_final(&ctx, tag);
    crypto_wipe(polyKey, sizeof polyKey);
}

void aeadSeal(uint8_t *ct, uint8_t tag[16], const uint8_t key[32], const uint8_t nonce[12], const uint8_t *ad,
              size_t adLen, const uint8_t *pt, size_t ptLen) {
    crypto_chacha20_ietf(ct, pt, ptLen, key, nonce, 1);
    aeadTag(tag, key, nonce, ad, adLen, ct, ptLen);
}

bool aeadOpen(uint8_t *pt, const uint8_t key[32], const uint8_t nonce[12], const uint8_t *ad, size_t adLen,
              const uint8_t *ct, size_t ctLen, const uint8_t tag[16]) {
    uint8_t want[16];
    aeadTag(want, key, nonce, ad, adLen, ct, ctLen);
    if (crypto_verify16(want, tag) != 0) {
        wipe(pt, ctLen);
        return false;
    }
    crypto_chacha20_ietf(pt, ct, ctLen, key, nonce, 1);
    return true;
}

void deriveKey(uint8_t out[32], const uint8_t *ikm, size_t ikmLen, const char *info) {
    crypto_sha512_hkdf(out, 32, ikm, ikmLen, nullptr, 0, (const uint8_t *)info, strlen(info));
}

void authMac(uint8_t out[32], const uint8_t kAuth[32], const uint8_t challenge[16], const uint8_t phoneNonce[16],
             uint8_t role) {
    uint8_t msg[33], mac[64];
    memcpy(msg, challenge, 16);
    memcpy(msg + 16, phoneNonce, 16);
    msg[32] = role;
    crypto_sha512_hmac(mac, kAuth, 32, msg, sizeof msg);
    memcpy(out, mac, 32);
    crypto_wipe(mac, sizeof mac);
}

bool authCheck(const uint8_t kAuth[32], const uint8_t challenge[16], const uint8_t phoneNonce[16], uint8_t role,
               const uint8_t mac[32]) {
    uint8_t want[32];
    authMac(want, kAuth, challenge, phoneNonce, role);
    bool ok = crypto_verify32(want, mac) == 0;
    crypto_wipe(want, sizeof want);
    return ok;
}

void x25519Public(uint8_t pub[32], const uint8_t secret[32]) { crypto_x25519_public_key(pub, secret); }

void claimKey(uint8_t kClaim[32], const uint8_t tagSecret[32], const uint8_t tagPub[32], const uint8_t phonePub[32]) {
    uint8_t ikm[96];
    crypto_x25519(ikm, tagSecret, phonePub);
    memcpy(ikm + 32, tagPub, 32);
    memcpy(ikm + 64, phonePub, 32);
    deriveKey(kClaim, ikm, sizeof ikm, INFO_CLAIM);
    crypto_wipe(ikm, sizeof ikm);
}

void sha512Check16(uint8_t out[16], const uint8_t *p, size_t n) {
    uint8_t h[64];
    crypto_sha512(h, p, n);
    memcpy(out, h, 16);
}

void wipe(void *p, size_t n) { crypto_wipe(p, n); }
