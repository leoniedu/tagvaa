# m7_track firmware Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A Tag firmware (`m7_track`) that records every outing by itself as an encrypted 1 Hz track with stroke times, keeps it in flash until a team phone confirms it, and serves it over a Bluetooth sync protocol; plus a Mac bench client that speaks that protocol.

**Architecture:** Plain C++ libraries (host-tested on the Mac, as `lib/power` and `lib/stroke` are) do all the logic: crypto wrapper over vendored Monocypher, track codec, key store, block store, transport detector, outing recorder, sync engine. `src/m7_track/main.cpp` is glue copied from `m6_power`: sensors, GNSS, CSC cadence, a GATT sync service, USB commands. A Python client (`scripts/tag_sync.py`, bleak + cryptography) is the second, independent implementation of the protocol and the bench test.

**Tech Stack:** PlatformIO (nordicnrf52 11.0.0, Meshtastic's Adafruit nRF52 core, pinned in `platformio.ini`), C++17, Monocypher 4.0.2 (C99), Python 3 with bleak and cryptography.

**Spec:** `docs/superpowers/specs/2026-12-06-team-sessions-design.md` (project 1, firmware part). Context: `docs/superpowers/specs/2026-12-06-coach-app-summary.md`.

This is the first of four plans for project 1: firmware (this one), the Cloudflare service, the iPhone app, the LoRa range test. The Reference section below is the contract the app plan builds on; Task 9 publishes it as `docs/tag_protocol.md`.

## Global Constraints

- `lib/` code is plain C++17 with no Arduino headers, so it builds on the Mac; each host test file starts with a comment giving its compile-and-run command, as `test/host/record_log_test.cpp` does.
- Monocypher 4.0.2, vendored unmodified (tarball sha256 `38d07179738c0c90677dba3ceb7a7b8496bcfea758ba1a53e803fed30ae0879c`, dual CC0-1.0 / BSD-2-Clause).
- All multi-byte integers on the wire and in flash are little-endian.
- Flash: keys `0x6C000–0x6E000`, meta log `0x6E000–0x70000`, blocks `0x70000–0xED000`. The firmware image must end below `0x6C000` (checked at build).
- `m7_track` never transmits LoRa: the radio is initialised and put to sleep.
- Positions never leave the Tag over Bluetooth except inside sealed blocks (USB serial may show them).
- An unclaimed Tag records nothing. No recording while on USB power.
- CSC cadence behaves exactly as in `m6_power` (same detector, tracker, notify every 1 s).
- `src/m6_power` stays as it is (its battery runs are pending). Shared `lib/` changes must keep it building and its host tests passing; Task 3's bug fix reaches it when it is rebuilt.
- Commits: conventional commits, subject under 72 characters, ending with `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>`. Never push. Work on a feature branch, not `main`.

## Review Focus

1. **Power loss mid-outing** (battery empty, brown-out): the outing has no END record, at most the unsealed chunk (~1 min) is lost, the store finds its head after reboot, and the next outing gets a new id. Test: Task 6, `reboot_mid_outing`.
2. **Nobody syncs for days**: the ring wraps, the oldest unconfirmed outing loses blocks, `lostOutings` counts each outing once, and the rest of a partly overwritten outing still lists and decrypts. Test: Task 5, `wrap_counts_lost_once_and_keeps_tail`.
3. **Phone drops mid-READ or mid-CLAIM**: the session resets, a READ resumes from any chunk, a half-done claim leaves the Tag unclaimed. Test: Task 7, `disconnect_mid_claim_leaves_unclaimed` and `read_resumes_from_chunk`.
4. **No time yet when an outing starts** (Tag woke under a roof): seconds with `utc_s = 0` are recorded as KEY records and the track switches to real time at the first fix. Test: Task 2, `unknown_time_then_fix`.
5. **Re-key or release while recording**: the outing ends with `KeyChange`, a new one starts under the new key if still paddling, old blocks keep their old `keyGen`. Test: Task 6, `rekey_mid_outing_starts_new_outing`.

---

## Reference (normative)

### Crypto

- AEAD: ChaCha20-Poly1305 as in RFC 8439 (12-byte nonce, 16-byte tag), built from Monocypher's `crypto_chacha20_ietf` and `crypto_poly1305`. This is CryptoKit's `ChaChaPoly`.
- KDF: HKDF-SHA512 (RFC 5869), empty salt, 32-byte output: `derive(ikm, info)`. Monocypher `crypto_sha512_hkdf`; CryptoKit `HKDF<SHA512>`.
- Team keys: `dataKey` (32 bytes) and `adminKey` (32 bytes), generation `keyGen` (u32, starts at 1, grows by 1 at each re-key).
- Derived keys (info strings are ASCII, no terminator):

  | Key | Derivation |
  |---|---|
  | `K_out` (seals blocks) | `derive(dataKey, "tagvaa outing v1")` |
  | `K_auth_data` | `derive(dataKey, "tagvaa auth v1")` |
  | `K_auth_admin` | `derive(adminKey, "tagvaa admin v1")` |
  | `K_rekey` | `derive(adminKey, "tagvaa rekey v1")` |
  | `K_claim` | `derive(shared ‖ tagPub ‖ phonePub, "tagvaa claim v1")`, `shared = X25519(secret, otherPub)` |

- Auth MAC: first 32 bytes of `HMAC-SHA512(K_auth_role, challenge(16) ‖ phoneNonce(16) ‖ role(1))`, role 1 = data, 2 = admin; compared in constant time (`crypto_verify32`).

### Flash layout

| Region | Range | Content |
|---|---|---|
| Keys | `0x6C000–0x6E000` (2 pages) | `KeyStore`, A/B pages of 128-byte entries |
| Meta | `0x6E000–0x70000` (2 pages) | `RecordLog` of 32-byte records: CONFIRM, LOST |
| Blocks | `0x70000–0xED000` (125 pages, 1000 blocks) | ring of 512-byte sealed blocks |

Key entry (128 bytes): `0` type `0x4B`, `1` version 1, `2–3` zero, `4–7` keyGen, `8–11` entrySeq (grows by 1 per entry), `12–15` zero, `16–47` dataKey, `48–79` adminKey, `80–111` zero, `112–127` first 16 bytes of SHA-512 over bytes 0–111. Valid if byte 0 is `0x4B` and the check matches; the valid entry with the largest entrySeq wins. Bytes 4–127 are written before bytes 0–3.

Meta records (32 bytes, `RecordLog`): `0x01` CONFIRM, bytes 4–11 outingId; `0x02` LOST, bytes 4–5 cumulative lost count (u16). When the log is full: `clear()`, then append LOST with the current count and one CONFIRM per confirmed outing still in the store. Losing confirmations to a brown-out here only causes re-uploads, which the service ignores by outingId.

### Block (512 bytes)

| Bytes | Field |
|---|---|
| 0 | type `0xA7` |
| 1 | format version `1` |
| 2 | flags: bit0 first chunk of the outing, bit1 last chunk (holds END) |
| 3 | `0` |
| 4–7 | blockSeq u32: global, +1 per block written, never reused |
| 8–11 | keyGen u32 |
| 12–19 | outingId u64 (8 random bytes from the hardware RNG at outing start) |
| 20–23 | chunkIndex u32 (0, 1, 2, … within the outing) |
| 24–25 | ptLen u16 (1–464) |
| 26–31 | `0` |
| 32–495 | ciphertext (ptLen bytes), then `0xFF` padding |
| 496–511 | Poly1305 tag |

Sealed with `K_out` of that keyGen, nonce `outingId(8) ‖ chunkIndex(4)`, AAD = bytes 0–31. Written bytes 4–511 first, bytes 0–3 last. All `0xFF` = free; byte 0 `0xFF` but not all `0xFF` = torn, skipped. Each chunk's plaintext starts with a KEY record, so every block decodes on its own.

### Track format v1 (block plaintext)

One record per second of an outing, `utc_s` advancing by 1 per DELTA.

- **KEY** (20 bytes + strokes): `0` `0x01`; `1` flags (bit0 fix, bit1 rateValid, bit2 transport); `2–5` utc_s u32 (0 = unknown); `6–9` lat i32 (1e-7°); `10–13` lon i32 (1e-7°); `14–15` speed u16 (cm/s); `16` course u8 (deg × 256/360); `17` rate u8 (strokes/min × 2); `18` quality u8 (min(sats,15) << 4 | min(round(hdop × 2), 15)); `19` stroke count n (0–3); then n stroke offsets u8 (1/256 s into the second). Fields without a fix are 0.
- **DELTA** (1–9 bytes): head byte: bit7 = 1, bit6 fix, bit5 rateValid, bits0–1 stroke count n, bits2–4 = 0. If fix: dlat i8, dlon i8 (units of 1e-6° from the previous reconstructed position), speed u8 (0.05 m/s, saturating at 255), course u8, quality u8. If rateValid: rate u8. Then n stroke offsets u8.
- **END** (6 bytes): `0` `0x02`; `1` reason (1 quiet, 2 USB power, 3 low battery, 4 key change); `2–5` utc_s u32.

The encoder writes a KEY instead of a DELTA when: it is the first record of a chunk; `utc_s` is 0 or not the previous `utc_s` + 1; the second has a fix but the previous record had none; |dlat| or |dlon| > 127; 60 s have passed since the last KEY; the second is a transport point. The encoder tracks the decoder's reconstructed position, so deltas never drift.

### Sync protocol (GATT)

Service `5a1d0001-7c4e-4f0b-9b8e-74616776610a`, advertised in the primary advertising packet next to the CSC UUID; the name moves to the scan response.

| Characteristic | UUID | Properties |
|---|---|---|
| Control | `5a1d0002-7c4e-4f0b-9b8e-74616776610a` | write, indicate (max 244 bytes) |
| Data | `5a1d0003-7c4e-4f0b-9b8e-74616776610a` | notify (max 244 bytes) |

Requests are written to Control as `[op][payload]`; every request gets one indication `[op | 0x80][status][payload]`. Status: 0 OK, 1 BAD_REQUEST, 2 NOT_AUTHENTICATED, 3 AUTH_FAILED, 4 NOT_CLAIMED, 5 ALREADY_CLAIMED, 6 NOT_FOUND, 7 STALE_KEYGEN, 8 BUSY, 9 STORE_ERROR.

| Op | Request payload | Response payload | Needs |
|---|---|---|---|
| `0x01` HELLO | — | proto u8 (=1), fw u16 (=0x0701), tagId 6 (factory address, LSB first), claimed u8, keyGen u32, challenge 16, blocksUsed u16, blocksTotal u16, lostOutings u16 | — |
| `0x02` AUTH | role u8, phoneNonce 16, mac 32 | — | a fresh challenge |
| `0x03` LIST | startIndex u16 | total u16, n u8 (≤ 11), n × entry 20 | data |
| `0x04` READ | outingId u64, fromChunk u32 | (sent after the blocks) outingId u64, chunksSent u32 | data |
| `0x05` CONFIRM | outingId u64 | — | data |
| `0x10` CLAIM_BEGIN | phonePub 32 | tagPub 32 | unclaimed |
| `0x11` CLAIM_KEYS | sealed 84 | — | CLAIM_BEGIN in this session |
| `0x12` REKEY | nonce 12, sealed 84 | — | claimed |
| `0x13` RELEASE | — | — | admin |

- HELLO makes a new random challenge and clears the session's auth. AUTH spends the challenge (one attempt per HELLO). Admin auth also grants data. Disconnect clears the session.
- LIST entry: outingId u64, firstBlockSeq u32, blocks u16, keyGen u32, flags u8 (bit0 confirmed, bit1 closed, bit2 has END), `0`. Oldest first.
- READ streams the outing's blocks from `fromChunk`, in chunkIndex order, skipping overwritten chunks, on Data as frames `[chunkIndex u32][part u8][bytes]`: part 0 = block bytes 0–235, part 1 = 236–471, part 2 = 472–511. The phone checks each block's tag and re-READs from the first bad chunk.
- CONFIRM of the outing being recorded is BAD_REQUEST; of an unknown outing NOT_FOUND; repeating it is OK.
- CLAIM: the Tag makes a fresh X25519 secret per CLAIM_BEGIN (kept in RAM for the session). CLAIM_KEYS sealed = ChaChaPoly(`K_claim`, nonce 12 × `0x00`, AAD ASCII `tagvaa claim`, pt = dataKey ‖ adminKey ‖ keyGen u32).
- REKEY sealed = ChaChaPoly(`K_rekey` of the current adminKey, the given nonce, AAD = current keyGen u32, pt = newDataKey ‖ newAdminKey ‖ newKeyGen u32). Accepted only if it opens and newKeyGen > keyGen (else STALE_KEYGEN), so any team phone can carry an admin's re-key.
- RELEASE erases keys, blocks and meta: the Tag is unclaimed.
- After CLAIM_KEYS, REKEY or RELEASE succeeds, an outing being recorded ends with reason 4.

### Test vectors (computed with CryptoKit, 2026-12-06)

`dataKey` = bytes `00..1f`, `adminKey` = `20..3f`, challenge = `a0..af`, phoneNonce = `b0..bf`.

| What | Value |
|---|---|
| RFC 8439 §2.8.2 tag | `1ae10b594f09e26a7e902ecbd0600691` (ciphertext starts `d31a8d34648e60db7b86afbc53ef7ec2`) |
| `K_out` | `a7a9e4474c15bc48461115347c3e8dd4c220adb84743754260b21b649784dcfe` |
| `K_auth_data` | `f1b0901178443c707ebd35427fce7da4cd5b018db1fca58f8807befd8d131ad5` |
| `K_auth_admin` | `3d3a1817cd7261c9a4f18c2fe10d3ea855f0aec665a01de7edddf3d105a806ab` |
| `K_rekey` | `2c8e9800beda74103a5a3d05b4ad1335aafda93b36ff8a343392cd601ad46842` |
| data MAC (role 1) | `a19d5e63f6e6a567a0aeee5e3a21d7d9617e3ebd7ac94b7d3542705b85009df5` |
| admin MAC (role 2) | `aa8d5ffe202f74c16021ce3cfb980d3effafd916f251db8ab92856fbe7feb7ab` |
| block: header | `a701010007000000010000008877665544332211020000000400000000000000` (blockSeq 7, keyGen 1, outingId `0x1122334455667788`, chunk 2, ptLen 4) |
| block: pt `10203040` → ct, tag | `3d3daf47`, `24fa7be978eb2cb87c67bcd05faac2f8` |
| claim: phone secret (RFC 7748 Alice) | `77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a` |
| claim: tag secret (RFC 7748 Bob) | `5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb` |
| claim: shared | `4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742` |
| `K_claim` | `68470772e886c45ad0a50974b39c7eb94f61c37adb27040740f33c0479998ace` |
| claim sealed (keys above, keyGen 1) | `7615be6432889f5c58e4c3d75f16ef8798e0e01aff6b5541ce6161653679c9fc8e13d0317ef712b2de7b2abf82e24183c7a5070cd8582e5e416a27b855f122c0cf2d0e6fc3032d13b77a1fe6c19f45e709a3b564` |
| rekey sealed (nonce `c0..cb`, AAD keyGen 1, new keys `40..5f`/`60..7f`, keyGen 2) | `be096225897bbb1124c74ea59d1424d8e1943ca899827c24c4c30b5f97b1359181dcacb1f755fe8abe93e6f6f826b88a90935469ba7481008e6cd4f9ada0e84f5c8b6fc2c447d5fd5631ef95faedd791cf199c52` |

---

### Task 1: Monocypher and the crypto wrapper

**Files:**
- Create: `lib/monocypher/monocypher.c`, `monocypher.h`, `monocypher-ed25519.c`, `monocypher-ed25519.h`, `LICENCE.md` (from the tarball's `src/` and `src/optional/`, flattened; the optional file already includes `"monocypher.h"`)
- Create: `lib/tagcrypto/tagcrypto.h`, `lib/tagcrypto/tagcrypto.cpp`
- Test: `test/host/tagcrypto_test.cpp`

**Interfaces:**
- Produces (namespace-free, `tagcrypto.h`):
  - `constexpr size_t KEY_SIZE = 32, NONCE_SIZE = 12, TAG_SIZE = 16;` and the five info strings as `extern const char INFO_OUTING[], INFO_AUTH[], INFO_ADMIN[], INFO_REKEY[], INFO_CLAIM[];`
  - `void aeadSeal(uint8_t *ct, uint8_t tag[16], const uint8_t key[32], const uint8_t nonce[12], const uint8_t *ad, size_t adLen, const uint8_t *pt, size_t ptLen);`
  - `bool aeadOpen(uint8_t *pt, const uint8_t key[32], const uint8_t nonce[12], const uint8_t *ad, size_t adLen, const uint8_t *ct, size_t ctLen, const uint8_t tag[16]);` (false on a bad tag; `pt` is then wiped)
  - `void deriveKey(uint8_t out[32], const uint8_t *ikm, size_t ikmLen, const char *info);`
  - `void authMac(uint8_t out[32], const uint8_t kAuth[32], const uint8_t challenge[16], const uint8_t phoneNonce[16], uint8_t role);`
  - `bool authCheck(const uint8_t kAuth[32], const uint8_t challenge[16], const uint8_t phoneNonce[16], uint8_t role, const uint8_t mac[32]);`
  - `void x25519Public(uint8_t pub[32], const uint8_t secret[32]);`
  - `void claimKey(uint8_t kClaim[32], const uint8_t tagSecret[32], const uint8_t tagPub[32], const uint8_t phonePub[32]);`
  - `void sha512Check16(uint8_t out[16], const uint8_t *p, size_t n);` (first 16 bytes of SHA-512, for KeyStore)

- [ ] **Step 1: Vendor Monocypher.** Download `https://monocypher.org/download/monocypher-4.0.2.tar.gz` into a scratch directory, check its sha256 against Global Constraints, copy the five files listed above into `lib/monocypher/`. Run `cc -std=c99 -O2 -c lib/monocypher/monocypher.c -o .pio/monocypher.o && cc -std=c99 -O2 -c lib/monocypher/monocypher-ed25519.c -o .pio/monocypher-ed25519.o`; expected: no errors.
- [ ] **Step 2: Write the failing tests** in `test/host/tagcrypto_test.cpp` (header comment: the two `cc` lines above, then `c++ -std=c++17 -Wall -I lib/tagcrypto -I lib/monocypher lib/tagcrypto/tagcrypto.cpp test/host/tagcrypto_test.cpp .pio/monocypher.o .pio/monocypher-ed25519.o -o .pio/tagcrypto_test && .pio/tagcrypto_test`). Every expected value is from Reference → Test vectors:
  - `rfc8439_vector`: seal the RFC text with key `80..9f`, nonce `070000004041424344454647`, AAD `50515253c0c1c2c3c4c5c6c7` → tag and first 16 ciphertext bytes as listed; `aeadOpen` gives the plaintext back.
  - `open_rejects_tamper`: flip one ciphertext bit → `aeadOpen` false and the output all zero.
  - `derived_keys`: `K_out`, `K_auth_data`, `K_auth_admin`, `K_rekey` from `dataKey`/`adminKey`.
  - `auth_macs`: data and admin MACs; `authCheck` true for them, false with one bit flipped or the other role.
  - `claim_vector`: `x25519Public` of the tag secret, `claimKey` → `K_claim`; `aeadOpen` of the claim sealed bytes (nonce zero, AAD `tagvaa claim`) → `dataKey ‖ adminKey ‖ 01000000`.
  - `rekey_vector`: `aeadOpen` with `K_rekey`, nonce `c0..cb`, AAD `01000000` → `40..5f ‖ 60..7f ‖ 02000000`.
  - `block_vector`: seal `10203040` with `K_out`, nonce `8877665544332211 02000000`, AAD = the listed header → listed ct and tag.
- [ ] **Step 3: Run it.** Expected: compile error (no `tagcrypto.h`).
- [ ] **Step 4: Implement `tagcrypto.cpp`.** AEAD per RFC 8439 §2.8: Poly1305 key = first 32 bytes of `crypto_chacha20_ietf` keystream at counter 0; encrypt from counter 1; MAC over `ad ‖ pad16 ‖ ct ‖ pad16 ‖ le64(adLen) ‖ le64(ctLen)`; compare with `crypto_verify16`. `deriveKey` = `crypto_sha512_hkdf` with an empty salt. Wipe secrets with `crypto_wipe`.
- [ ] **Step 5: Run it.** Expected: `tagcrypto_test: all passed`.
- [ ] **Step 6: Commit** `feat(crypto): vendor Monocypher 4.0.2 and the tagcrypto wrapper`.

### Task 2: Track codec

**Files:**
- Create: `lib/track/track_codec.h`, `lib/track/track_codec.cpp`
- Test: `test/host/track_codec_test.cpp`

**Interfaces:**
- Produces:
  ```cpp
  enum class EndReason : uint8_t { Quiet = 1, UsbPower = 2, LowBattery = 3, KeyChange = 4 };
  struct TrackSecond {
      uint32_t utc_s = 0;          // 0 = time unknown
      bool fix = false;            // a fresh fix this second
      double lat = 0, lon = 0;     // degrees
      float speed_ms = 0, course_deg = 0, hdop = 99.9f;
      uint8_t sats = 0;
      bool rateValid = false;
      float rate = 0;              // strokes/min
      uint8_t strokes = 0;         // 0..3
      uint8_t strokeAt[3] = {};    // 1/256 s into the second
  };
  struct TrackPoint : TrackSecond { bool transport = false; };
  class TrackEncoder {
    public:
      void restart();  // the next record is a KEY
      size_t second(const TrackSecond &s, bool transport, uint8_t *out, size_t cap); // bytes written; 0 if it doesn't fit (state unchanged)
      size_t end(EndReason r, uint32_t utc_s, uint8_t *out, size_t cap);
  };
  struct DecodeResult { bool ok = false, ended = false; EndReason endReason{}; uint32_t endUtc = 0; size_t points = 0; };
  DecodeResult decodeChunk(const uint8_t *p, size_t n, void (*onPoint)(const TrackPoint &, void *), void *ctx);
  ```

- [ ] **Step 1: Write the failing tests** (header comment: `c++ -std=c++17 -Wall -I lib/track lib/track/track_codec.cpp test/host/track_codec_test.cpp -o .pio/track_codec_test && .pio/track_codec_test`):
  - `delta_sizes`: after a KEY, a second with fix, rate and 1 stroke encodes to 8 bytes; no fix, rate, no stroke to 2 bytes; the first record after `restart()` is 20 bytes + strokes.
  - `buoy_turn_round_trip`: 120 s around a 25 m-radius circle at 2 m/s near (−12.97, −38.51), utc from 1765000000, rate 60, one stroke per second at offset 128 → decodes to 120 points; |lat − in| and |lon − in| ≤ 5e-7°; speed within 0.025 m/s; course within 0.71°; rate within 0.25; stroke offsets equal; utc consecutive. The test also writes the first 464-byte chunk to `test/host/fixtures/buoy_turn_chunk.bin` (committed; Task 9's Python decoder reads it).
  - `key_every_60s`: 200 straight seconds produce KEYs at seconds 0, 60, 120, 180 (count records by first byte).
  - `key_on_jump`: a 20 m jump in one second → KEY; then deltas again.
  - `key_on_time_gap`: utc skips one second → KEY with the new utc.
  - `unknown_time_then_fix`: 5 seconds with `utc_s = 0`, no fix → 5 KEYs with utc 0 and flag bit0 clear; then a fix with real utc → KEY with that utc, then deltas.
  - `transport_key`: `transport = true` → KEY with flags bit2 set; decoded `transport` true.
  - `end_record`: `end(LowBattery, t)` decodes as `ended`, reason 3, `endUtc` t.
  - `does_not_fit`: with `cap` one byte short of the record, `second()` returns 0 and the next call with room produces the same bytes as without the failed call.
  - `truncated_input`: decoding a chunk cut inside a record → `ok == false`; a leading DELTA (no KEY) → `ok == false`.
- [ ] **Step 2: Run it.** Expected: compile error.
- [ ] **Step 3: Implement** per Reference → Track format v1 (quantisation by `lround`; speed in DELTA saturates at 255; course wraps mod 256).
- [ ] **Step 4: Run it.** Expected: all passed.
- [ ] **Step 5: Commit** `feat(track): 1 Hz track codec with keyframes and stroke times` (with the fixture).

### Task 3: End an outing by displacement, not GPS speed

`m6_power` keeps paddling mode on while still because GPS speed reads up to 1.65 m/s at rest (devlog, M6). Moving now means displacement between good fixes.

**Files:**
- Modify: `lib/power/mode_controller.h` (`ModeParams`: remove `stillSpeed`, add `uint32_t moveWindowMs = 60000; float moveMinM = 30.0f;`; private ring of good fixes covering the window)
- Modify: `lib/power/mode_controller.cpp` (`fix()` in Paddling)
- Test: `test/host/mode_controller_test.cpp`

**Interfaces:**
- Produces: `ModeController` with the same public API; `lastMoving_` is set when the good fix now is ≥ `moveMinM` from the oldest good fix that is ≥ `moveWindowMs` old (and at most `moveWindowMs + 10 s` old).

- [ ] **Step 1: Write the failing tests** (append to the existing file, same compile command):
  - `still_with_noisy_speed_goes_idle`: enter Paddling by strokes; then no rate, good fixes each second with `speed_ms = 1.65` and ±5 m jitter around one point → Idle no later than `quietMs + 61 s` after the last rate.
  - `slow_drift_stays_paddling`: no rate, good fixes moving 1.0 m/s in a straight line → still Paddling after 10 min.
  - `poor_fixes_ignored_for_moving`: fixes moving 1.0 m/s but with 4 satellites → Idle after `quietMs`.
- [ ] **Step 2: Run it.** Expected: `still_with_noisy_speed_goes_idle` fails (stays Paddling); the existing tests pass.
- [ ] **Step 3: Implement** the displacement rule; keep everything else in `fix()` and `enterIdle()` (the 3-fix anchor ring) as it is.
- [ ] **Step 4: Run it, then rebuild `m6_power`.** Run the test command; then `.venv/bin/pio run -e m6_power`. Expected: all passed; build succeeds. (m6 gets the fix too; its battery runs have not started.)
- [ ] **Step 5: Commit** `fix(power): leave paddling by displacement, not GPS speed`.

### Task 4: Key store

**Files:**
- Create: `test/host/fake_flash.h` (the `FakeFlash` of `record_log_test.cpp`, copied into a header; `record_log_test.cpp` keeps its own with `failWrites`/`failErases`, plus `tearNextWrite` that writes only the first half of the next write)
- Create: `lib/track/key_store.h`, `lib/track/key_store.cpp`
- Test: `test/host/key_store_test.cpp`

**Interfaces:**
- Consumes: `FlashIo` (`lib/power/record_log.h`), `sha512Check16` (Task 1).
- Produces:
  ```cpp
  struct TeamKeys { uint32_t keyGen = 0; uint8_t dataKey[32] = {}, adminKey[32] = {}; };
  class KeyStore {
    public:
      KeyStore(FlashIo &io, uint32_t start); // uses [start, start + 2 pages)
      void begin();
      bool claimed() const;
      const TeamKeys &keys() const;          // valid when claimed()
      bool set(const TeamKeys &k);           // appends an entry; A/B when a page is full
      bool erase();                          // both pages; unclaimed
  };
  ```

- [ ] **Step 1: Write the failing tests** (compile with `lib/power/record_log.cpp`, `lib/tagcrypto/tagcrypto.cpp` and the Monocypher objects):
  - `empty_is_unclaimed`; `set_then_reload` (new `KeyStore` over the same flash → same keys); `latest_wins` (three `set`s → keyGen of the last); `page_flip` (40 `set`s → still the last, the other page was erased once); `torn_entry_ignored` (`tearNextWrite` on a `set` → reload gives the previous keys); `corrupt_check_ignored` (flip a key byte in flash → that entry ignored); `erase_unclaims`.
- [ ] **Step 2: Run it.** Expected: compile error.
- [ ] **Step 3: Implement** per Reference → Flash layout → key entry.
- [ ] **Step 4: Run it.** Expected: all passed.
- [ ] **Step 5: Commit** `feat(track): key store with A/B pages`.

### Task 5: Block store

**Files:**
- Create: `lib/track/block_store.h`, `lib/track/block_store.cpp`
- Test: `test/host/block_store_test.cpp`

**Interfaces:**
- Consumes: `FlashIo`, `RecordLog` (`lib/power/record_log.h`), `test/host/fake_flash.h`.
- Produces:
  ```cpp
  constexpr uint32_t BLOCK_SIZE = 512, BLOCK_HEADER = 32, BLOCK_PT_MAX = 464, BLOCK_TAG_AT = 496;
  constexpr int MAX_OUTINGS = 512;
  struct OutingInfo { uint64_t outingId; uint32_t firstBlockSeq; uint16_t blocks; uint32_t keyGen; bool confirmed, closed, hasEnd; };
  class BlockStore {
    public:
      BlockStore(FlashIo &io, uint32_t start, uint32_t end, RecordLog &meta);
      void begin();                                   // scan blocks and meta
      uint32_t nextBlockSeq() const;
      bool append(const uint8_t block[BLOCK_SIZE]);   // at the head; erases the head page first if needed
      int outingCount() const;
      bool outing(int i, OutingInfo &o) const;        // oldest first
      bool readBlock(uint64_t outingId, uint32_t chunkIndex, uint8_t out[BLOCK_SIZE]) const;
      bool confirm(uint64_t outingId);
      void setRecording(uint64_t outingId);           // 0 = none; that outing is not closed
      uint16_t lostOutings() const;
      uint32_t blocksUsed() const, blocksTotal() const;
      bool eraseAll();
  };
  ```
  Blocks here are opaque except for the header fields; the store never decrypts.

- [ ] **Step 1: Write the failing tests** (blocks built by a test helper with given header fields; region of 4 pages = 32 blocks for most tests):
  - `append_list_read`: two outings of 3 and 2 blocks → 2 outings, oldest first, `blocks` 3 and 2, `readBlock` returns the bytes written.
  - `reload_finds_head`: new `BlockStore` over the same flash → same listing; `nextBlockSeq` = last + 1.
  - `torn_block_skipped`: tear the last write → not listed after reload, and the next append goes after it.
  - `confirm_persists`: confirm one outing, reload → `confirmed`; confirming again returns true; unknown id → false.
  - `wrap_counts_lost_once_and_keeps_tail`: fill past the end with one long unconfirmed outing then a new one → the first page is erased, `lostOutings` = 1 (not one per block), the old outing still lists its remaining blocks and `readBlock` works for a surviving chunk.
  - `wrap_over_confirmed_is_not_lost`: same with the old outing confirmed → `lostOutings` 0.
  - `meta_compaction`: 300 confirms on a 2-page meta log → still all confirmed after reload.
  - `erase_all`: everything gone, `lostOutings` 0, `nextBlockSeq` 0.
- [ ] **Step 2: Run it.** Expected: compile error.
- [ ] **Step 3: Implement** per Reference → Flash layout, Block (write bytes 4–511 then 0–3; `hasEnd` from flags bit1; an outing's `closed` is true unless it is the one set by `setRecording`).
- [ ] **Step 4: Run it.** Expected: all passed.
- [ ] **Step 5: Commit** `feat(track): flash ring of sealed blocks with confirmations`.

### Task 6: Transport detector and outing recorder

**Files:**
- Create: `lib/track/transport_detector.h/.cpp`, `lib/track/outing_recorder.h/.cpp`
- Test: `test/host/outing_recorder_test.cpp`

**Interfaces:**
- Consumes: `TrackEncoder`, `decodeChunk` (Task 2); `BlockStore` (Task 5); `TeamKeys` (Task 4); `aeadSeal`, `aeadOpen`, `deriveKey`, `INFO_OUTING` (Task 1).
- Produces:
  ```cpp
  class Rng { public: virtual ~Rng() = default; virtual void fill(uint8_t *p, size_t n) = 0; };
  class TransportDetector {
    public:
      void second(bool rateValid, bool goodFix, double lat, double lon); // once a second
      bool transport() const;
  };
  class OutingRecorder {
    public:
      OutingRecorder(BlockStore &store, Rng &rng);
      void start(const TeamKeys &k);         // new random outingId, chunk 0
      bool active() const;
      uint64_t outingId() const;
      void second(const TrackSecond &s);     // 1 Hz
      void end(EndReason r, uint32_t utc_s); // END, seal the last chunk (flag bit1)
      uint32_t writeFailures() const;
  };
  ```
  Transport: enters when no valid rate in the last 120 s and good fixes 60 s apart are ≥ 420 m apart; leaves when the rate is valid for 10 consecutive seconds or that distance is < 240 m. Good fix: ≥ 6 satellites, HDOP ≤ 2. While in transport the recorder keeps one point every 30 s (a transport KEY) and drops the rest. A chunk is sealed when the next record does not fit in 464 bytes (then `restart()` and the record goes in the next chunk) and at `end()`.

- [ ] **Step 1: Write the failing tests** (decrypt every block with `K_out` and decode it, to check what was stored):
  - `outing_round_trip`: 15 min of paddling → blocks with consecutive chunkIndex from 0, first has flag bit0, last has bit1 and an END with reason 1; points decode to 900 seconds; about 8 bytes a second (total plaintext between 7 and 9 × 900).
  - `trailer_trip_is_sparse`: 10 min at 20 m/s with no rate → transport after ≤ 3 min; in transport about one point per 30 s, all with `transport` true.
  - `downwind_with_strokes_is_not_transport`: 10 min at 6 m/s with valid rate → no transport points.
  - `reboot_mid_outing`: record 5 min, drop the recorder without `end()`, new `BlockStore` + recorder over the same flash → the old outing lists with all sealed chunks and no END; a new `start()` gets a different outingId.
  - `rekey_mid_outing_starts_new_outing`: `end(KeyChange)`, `start()` with keyGen 2 → two outings, keyGens 1 and 2, the first ending with reason 4.
  - `nonce_never_repeats`: 3 outings → all (outingId, chunkIndex) pairs distinct.
- [ ] **Step 2: Run it.** Expected: compile error.
- [ ] **Step 3: Implement** both classes (header and sealing per Reference → Block; `blockSeq` from `store.nextBlockSeq()`).
- [ ] **Step 4: Run it.** Expected: all passed.
- [ ] **Step 5: Commit** `feat(track): outing recorder with transport detection`.

### Task 7: Sync engine

**Files:**
- Create: `lib/track/sync_engine.h`, `lib/track/sync_engine.cpp`
- Test: `test/host/sync_engine_test.cpp`

**Interfaces:**
- Consumes: `KeyStore`, `BlockStore`, `Rng`, everything in `tagcrypto.h`.
- Produces:
  ```cpp
  class SyncLink {
    public:
      virtual ~SyncLink() = default;
      virtual void indicate(const uint8_t *p, size_t n) = 0;   // Control response
      virtual bool notifyData(const uint8_t *p, size_t n) = 0; // false: no buffer now, retry later
  };
  class SyncEngine {
    public:
      SyncEngine(KeyStore &keys, BlockStore &store, Rng &rng, const uint8_t tagId[6], uint16_t fw = 0x0701);
      void disconnected();                                     // clears the session
      void command(const uint8_t *p, size_t n, SyncLink &link);
      void pump(SyncLink &link);                               // continues a READ
      bool keysChanged();                                      // true once after CLAIM_KEYS, REKEY or RELEASE
  };
  ```

- [ ] **Step 1: Write the failing tests.** A test phone in the test file builds requests with `tagcrypto` (it is the reference for the app); a fake `SyncLink` records indications and data frames and can refuse the next N `notifyData` calls.
  - `hello_unclaimed`: claimed 0, keyGen 0, proto 1, fw `0x0701`, 38-byte response.
  - `claim_flow`: CLAIM_BEGIN with the RFC 7748 Alice public key, test RNG returning Bob's secret → tagPub as in Test vectors; CLAIM_KEYS with the listed sealed bytes → OK, `keys()` = `00..1f`/`20..3f`, keyGen 1, `keysChanged()` true once.
  - `claim_when_claimed_refused` (ALREADY_CLAIMED); `claim_keys_without_begin_refused` (BAD_REQUEST); `disconnect_mid_claim_leaves_unclaimed`.
  - `auth_data_ok`, `auth_wrong_mac` (AUTH_FAILED), `auth_twice_needs_new_hello` (second AUTH → BAD_REQUEST), `list_without_auth` (NOT_AUTHENTICATED).
  - `list_pages`: 15 outings → two LISTs (11 + 4), `total` 15, entries oldest first.
  - `read_streams_blocks`: READ of a 3-block outing → 9 data frames, parts 0/1/2 sized 241/241/45, reassembled blocks open with `K_out`; then the 0x84 indication with chunksSent 3.
  - `read_waits_for_buffer`: link refuses 5 notifies → `pump()` resumes, nothing lost or duplicated.
  - `read_resumes_from_chunk`: READ with fromChunk 2 → only chunk 2.
  - `confirm_flow`: CONFIRM → OK and LIST shows confirmed; CONFIRM of the recording outing → BAD_REQUEST; unknown → NOT_FOUND.
  - `rekey_by_member_phone`: claimed with keyGen 1, data auth only, REKEY with the listed sealed bytes and nonce → OK, keyGen 2, keys `40..5f`/`60..7f`; the same REKEY again → STALE_KEYGEN; a tampered one → AUTH_FAILED.
  - `release_needs_admin`: RELEASE with data auth → NOT_AUTHENTICATED; with admin auth → OK, unclaimed, store empty.
- [ ] **Step 2: Run it.** Expected: compile error.
- [ ] **Step 3: Implement** per Reference → Sync protocol.
- [ ] **Step 4: Run it.** Expected: all passed.
- [ ] **Step 5: Commit** `feat(track): Bluetooth sync engine (claim, auth, list, read)`.

### Task 8: The m7_track firmware

**Files:**
- Modify: `platformio.ini` (add `m7_track` to `default_envs`; `[env:m7_track]` like `m6_power`, with `custom_app_end_max = 0x6C000`)
- Modify: `scripts/make_uf2.py` (`check_app_end(hex_path, limit)`: fail the build if the hex image's highest address ≥ `custom_app_end_max`, when the env sets it)
- Create: `lib/usb_power/usb_power.h` (`inline bool usbPowered()`: VBUS detect via `sd_power_usbregstatus_get` when the SoftDevice is enabled, else `NRF_POWER->USBREGSTATUS`)
- Modify: `lib/dfu_escape/dfu_escape.h` (`inline bool &dfuButtonNeedsUsb()`, default false; when true the 5 s hold enters the bootloader only if `usbPowered()`)
- Create: `src/m7_track/main.cpp` (from `src/m6_power/main.cpp`), `src/m7_track/gnss.cpp/.h` (copies), `src/m7_track/radio.cpp/.h` (copy; only `radioBegin()` is called, which leaves the radio asleep), `src/m7_track/flash_io_nrf.h` (copy with its buffer sized for `BLOCK_SIZE` and a check that `len` ≤ 512 and a multiple of 4)

**Interfaces:**
- Consumes: Tasks 1–7. `NrfRng : Rng` uses `sd_rand_application_vector_get` (retry while the pool is short).

What changes from `m6_power`:
- No `WindowAccumulator`/power log, no LoRa sends, `dfuButtonNeedsUsb() = true`.
- `KeyStore` at `0x6C000`, meta `RecordLog` at `0x6E000–0x70000`, `BlockStore` at `0x70000–0xED000`, `OutingRecorder`, `SyncEngine` with the factory id.
- Each second: build a `TrackSecond` (utc from `utcNow()`; fix when one arrived in the last 1.5 s; rate from `acf`; the strokes since the previous second with offsets from the second's start); start an outing when Paddling, claimed, not `usbPowered()` and the battery ≥ 3400 mV; end it with Quiet (back to Idle), UsbPower, LowBattery or KeyChange (`engine.keysChanged()`, then start again if still Paddling).
- GATT: the sync service and its two characteristics (Reference → Sync protocol). Control writes are copied into a 4-entry queue in the write callback and handled in `loop()` with the connection handle that wrote them; `pump()` every loop.
- Advertising: flags, appearance, CSC UUID and the sync service UUID in the advertising packet; the name alone in the scan response (the NUS UUID leaves the scan response; NUS still works once connected).
- Nordic UART: raw accelerometer lines, `# rate`, `# battery` and a status header without positions; `# idle_fix` lines (they hold lat/lon) go to USB only.
- USB commands: `status` (claimed, keyGen, outings, blocks used/total, lost, recording outingId, mode), `factory-reset` (keys, blocks, meta erased; prints `# factory reset done`), `dfu`.

- [ ] **Step 1: Build.** `.venv/bin/pio run -e m7_track`. Expected: success; `firmware/m7_track.uf2` written; the app-end check passes. Also `.venv/bin/pio run -e m6_power` still succeeds.
- [ ] **Step 2: Run every host test** (all `test/host/*_test.cpp` and the two replays). Expected: all pass.
- [ ] **Step 3: Flash and check on the bench** (USB serial and nRF Connect on a phone):
  - boot prints the name, `status` shows `claimed=0`;
  - nRF Connect shows CSC and the sync service UUID in the advertising data and the name in the scan response;
  - the CS300 pairs, shows the Tag's name, and shows ~60 rpm for a 1 Hz shake;
  - with USB connected a 5 s button hold enters the bootloader; on battery it does not;
  - unclaimed, a shake session records nothing (`status` outings 0).
- [ ] **Step 4: Commit** `feat(m7): m7_track firmware records encrypted outings`.

### Task 9: Bench client, end to end, and the protocol document

**Files:**
- Create: `scripts/tag_sync.py` (bleak + cryptography; subcommands `claim`, `list`, `pull`, `confirm`, `rekey`, `release`; keys in a JSON file given with `--keys`; `pull` writes each outing's decrypted points as CSV `utc,lat,lon,speed_ms,course_deg,sats,hdop,rate,strokes,stroke_at,transport`)
- Create: `scripts/test_tag_sync.py` (unittest: the Reference test vectors and a Python decode of a chunk produced by `test/host/track_codec_test.cpp`'s buoy-turn case, written to `test/host/fixtures/buoy_turn_chunk.bin` by that test)
- Create: `docs/tag_protocol.md` (Reference section of this plan, verbatim, plus "how the app should use it": HELLO → AUTH → LIST → READ → upload → CONFIRM; re-key flow; claim flow)
- Modify: `docs/devlog.md` (milestone row and section for M7 track; the paused uplink row loses its number), `README.md` (firmware table: `m7_track.uf2`)

- [ ] **Step 1: Write `scripts/test_tag_sync.py`** with the vectors and the fixture decode; run `.venv/bin/pip install cryptography` then `.venv/bin/python -m unittest scripts/test_tag_sync.py`. Expected: fails (no `tag_sync.py`).
- [ ] **Step 2: Implement `scripts/tag_sync.py`.** Run the unittest. Expected: passes.
- [ ] **Step 3: End to end on the bench** with the flashed Tag, on battery:
  - `claim --keys k.json` (generates keys, keyGen 1) → `status` over USB shows `claimed=1 keygen=1`;
  - a 5-minute 1 Hz shake by a window → `list` shows 1 closed outing with END;
  - `pull` → CSV with ~300 rows, positions near the window, rate ~60, one stroke per row;
  - `confirm` → `list` shows it confirmed;
  - `rekey` (keyGen 2) carried with data auth only → `status` shows `keygen=2`; a new shake outing pulls with the new key, the old one with the old key;
  - `release` with admin auth → `status` shows `claimed=0`, no outings.
- [ ] **Step 4: Write `docs/tag_protocol.md`, the devlog section and the README row.** Record the bench results in the devlog.
- [ ] **Step 5: Commit** `feat(m7): bench sync client and the Tag protocol document`.

### Task 10: On the water

**Files:**
- Modify: `docs/devlog.md` (results)

- [ ] **Step 1: Claim the crew's OC6 Tag; paddle one session that includes buoy turns, with a phone recording GPS (TagRecorder or Strava) in the boat.**
- [ ] **Step 2: `pull` the outing.** Expected: one outing, closed with END reason 1 within ~4 min of landing; ~8 bytes a second.
- [ ] **Step 3: Compare.** Overlay the Tag's track on the phone's: each buoy turn visible as a curve of points 1 s apart; the median distance between the tracks and the speed difference (10–30 s averages) go in the devlog. The CS300 showed cadence throughout.
- [ ] **Step 4: Leave the boat 24 h without syncing; then `status`.** Expected: no new outing (no false outing from mooring motion); battery drop noted.
- [ ] **Step 5: Commit** `docs: m7_track on the water`.
