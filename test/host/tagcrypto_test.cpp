// Host test for lib/tagcrypto: RFC 8439 AEAD, HKDF/HMAC-SHA512, X25519 claim; vectors from CryptoKit.
// cc -std=c99 -O2 -c lib/monocypher/monocypher.c -o .pio/monocypher.o && cc -std=c99 -O2 -c lib/monocypher/monocypher-ed25519.c -o .pio/monocypher-ed25519.o
// c++ -std=c++17 -Wall -I lib/tagcrypto -I lib/monocypher lib/tagcrypto/tagcrypto.cpp test/host/tagcrypto_test.cpp .pio/monocypher.o .pio/monocypher-ed25519.o -o .pio/tagcrypto_test && .pio/tagcrypto_test
#include "tagcrypto.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

static std::vector<uint8_t> hex(const char *s) {
    std::vector<uint8_t> v;
    for (; s[0] && s[1]; s += 2) {
        unsigned b;
        sscanf(s, "%2x", &b);
        v.push_back((uint8_t)b);
    }
    return v;
}

static std::vector<uint8_t> seq(uint8_t from, size_t n) {
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; i++) v[i] = (uint8_t)(from + i);
    return v;
}

static bool eq(const uint8_t *a, const std::vector<uint8_t> &b) { return memcmp(a, b.data(), b.size()) == 0; }

static const auto DATA_KEY = seq(0x00, 32), ADMIN_KEY = seq(0x20, 32);
static const auto CHALLENGE = seq(0xa0, 16), PHONE_NONCE = seq(0xb0, 16);

static void rfc8439_vector() {
    const char *text = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, "
                       "sunscreen would be it.";
    size_t n = strlen(text);
    auto key = seq(0x80, 32);
    auto nonce = hex("070000004041424344454647");
    auto ad = hex("50515253c0c1c2c3c4c5c6c7");
    std::vector<uint8_t> ct(n), back(n);
    uint8_t tag[16];
    aeadSeal(ct.data(), tag, key.data(), nonce.data(), ad.data(), ad.size(), (const uint8_t *)text, n);
    assert(eq(tag, hex("1ae10b594f09e26a7e902ecbd0600691")));
    assert(eq(ct.data(), hex("d31a8d34648e60db7b86afbc53ef7ec2")));
    assert(aeadOpen(back.data(), key.data(), nonce.data(), ad.data(), ad.size(), ct.data(), n, tag));
    assert(memcmp(back.data(), text, n) == 0);
}

static void open_rejects_tamper() {
    auto key = seq(0x80, 32);
    auto nonce = seq(0x01, 12);
    uint8_t pt[40], ct[40], out[40], tag[16];
    memset(pt, 0x5a, sizeof pt);
    aeadSeal(ct, tag, key.data(), nonce.data(), nullptr, 0, pt, sizeof pt);
    ct[7] ^= 0x01;
    memset(out, 0xee, sizeof out);
    assert(!aeadOpen(out, key.data(), nonce.data(), nullptr, 0, ct, sizeof ct, tag));
    for (uint8_t b : out) assert(b == 0);
}

static void derived_keys() {
    uint8_t k[32];
    deriveKey(k, DATA_KEY.data(), 32, INFO_OUTING);
    assert(eq(k, hex("a7a9e4474c15bc48461115347c3e8dd4c220adb84743754260b21b649784dcfe")));
    deriveKey(k, DATA_KEY.data(), 32, INFO_AUTH);
    assert(eq(k, hex("f1b0901178443c707ebd35427fce7da4cd5b018db1fca58f8807befd8d131ad5")));
    deriveKey(k, ADMIN_KEY.data(), 32, INFO_ADMIN);
    assert(eq(k, hex("3d3a1817cd7261c9a4f18c2fe10d3ea855f0aec665a01de7edddf3d105a806ab")));
    deriveKey(k, ADMIN_KEY.data(), 32, INFO_REKEY);
    assert(eq(k, hex("2c8e9800beda74103a5a3d05b4ad1335aafda93b36ff8a343392cd601ad46842")));
}

static void auth_macs() {
    uint8_t kData[32], kAdmin[32], mac[32];
    deriveKey(kData, DATA_KEY.data(), 32, INFO_AUTH);
    deriveKey(kAdmin, ADMIN_KEY.data(), 32, INFO_ADMIN);
    authMac(mac, kData, CHALLENGE.data(), PHONE_NONCE.data(), 1);
    assert(eq(mac, hex("a19d5e63f6e6a567a0aeee5e3a21d7d9617e3ebd7ac94b7d3542705b85009df5")));
    assert(authCheck(kData, CHALLENGE.data(), PHONE_NONCE.data(), 1, mac));
    assert(!authCheck(kData, CHALLENGE.data(), PHONE_NONCE.data(), 2, mac));
    mac[31] ^= 0x80;
    assert(!authCheck(kData, CHALLENGE.data(), PHONE_NONCE.data(), 1, mac));
    authMac(mac, kAdmin, CHALLENGE.data(), PHONE_NONCE.data(), 2);
    assert(eq(mac, hex("aa8d5ffe202f74c16021ce3cfb980d3effafd916f251db8ab92856fbe7feb7ab")));
    assert(authCheck(kAdmin, CHALLENGE.data(), PHONE_NONCE.data(), 2, mac));
    assert(!authCheck(kData, CHALLENGE.data(), PHONE_NONCE.data(), 2, mac));
}

static void claim_vector() {
    auto tagSecret = hex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
    auto phonePub = hex("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a"); // RFC 7748 Alice
    uint8_t tagPub[32], kClaim[32];
    x25519Public(tagPub, tagSecret.data());
    assert(eq(tagPub, hex("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f"))); // RFC 7748 Bob
    claimKey(kClaim, tagSecret.data(), tagPub, phonePub.data());
    assert(eq(kClaim, hex("68470772e886c45ad0a50974b39c7eb94f61c37adb27040740f33c0479998ace")));

    auto sealed = hex("7615be6432889f5c58e4c3d75f16ef8798e0e01aff6b5541ce6161653679c9fc8e13d0317ef712b2de7b2abf82e2418"
                      "3c7a5070cd8582e5e416a27b855f122c0cf2d0e6fc3032d13b77a1fe6c19f45e709a3b564");
    assert(sealed.size() == 84);
    uint8_t nonce[12] = {}, pt[68];
    const char *ad = "tagvaa claim";
    assert(aeadOpen(pt, kClaim, nonce, (const uint8_t *)ad, strlen(ad), sealed.data(), 68, sealed.data() + 68));
    assert(eq(pt, DATA_KEY));
    assert(eq(pt + 32, ADMIN_KEY));
    assert(eq(pt + 64, hex("01000000")));
}

static void rekey_vector() {
    uint8_t kRekey[32], pt[68];
    deriveKey(kRekey, ADMIN_KEY.data(), 32, INFO_REKEY);
    auto nonce = seq(0xc0, 12);
    auto ad = hex("01000000");
    auto sealed = hex("be096225897bbb1124c74ea59d1424d8e1943ca899827c24c4c30b5f97b1359181dcacb1f755fe8abe93e6f6f826b88"
                      "a90935469ba7481008e6cd4f9ada0e84f5c8b6fc2c447d5fd5631ef95faedd791cf199c52");
    assert(sealed.size() == 84);
    assert(aeadOpen(pt, kRekey, nonce.data(), ad.data(), ad.size(), sealed.data(), 68, sealed.data() + 68));
    assert(eq(pt, seq(0x40, 32)));
    assert(eq(pt + 32, seq(0x60, 32)));
    assert(eq(pt + 64, hex("02000000")));
}

static void block_vector() {
    uint8_t kOut[32], ct[4], tag[16];
    deriveKey(kOut, DATA_KEY.data(), 32, INFO_OUTING);
    auto header = hex("a701010007000000010000008877665544332211020000000400000000000000");
    auto nonce = hex("887766554433221102000000");
    auto pt = hex("10203040");
    aeadSeal(ct, tag, kOut, nonce.data(), header.data(), header.size(), pt.data(), pt.size());
    assert(eq(ct, hex("3d3daf47")));
    assert(eq(tag, hex("24fa7be978eb2cb87c67bcd05faac2f8")));
}

static void sha512_check16() {
    uint8_t out[16];
    sha512Check16(out, (const uint8_t *)"abc", 3); // FIPS 180-2 SHA-512("abc") starts ddaf35a1...
    assert(eq(out, hex("ddaf35a193617abacc417349ae204131")));
}

int main() {
    rfc8439_vector();
    open_rejects_tamper();
    derived_keys();
    auth_macs();
    claim_vector();
    rekey_vector();
    block_vector();
    sha512_check16();
    printf("tagcrypto_test: all passed\n");
    return 0;
}
