# Tag protocol (firmware `m7_track`, protocol 1)

How a team phone talks to a Tag: what is stored, how it is sealed, and the Bluetooth sync service.
Design: [team sessions](superpowers/specs/2026-12-06-team-sessions-design.md). Bench client:
`scripts/tag_sync.py`. Firmware side: `lib/tagcrypto`, `lib/track`, `src/m7_track`.

A claimed Tag records every outing by itself (Paddling mode, on battery, at or above 3.40 V):
one track record a second, sealed with the team's data key into 512-byte blocks in flash. Any
team phone that comes in range can copy the sealed blocks and pass them to the service as they
are; only team members, who hold the keys, can open them. An unclaimed Tag records nothing.

## Crypto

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

## Flash layout

| Region | Range | Content |
|---|---|---|
| Keys | `0x6C000–0x6E000` (2 pages) | `KeyStore`, A/B pages of 128-byte entries |
| Meta | `0x6E000–0x70000` (2 pages) | `RecordLog` of 32-byte records: CONFIRM, LOST |
| Blocks | `0x70000–0xED000` (125 pages, 1000 blocks) | ring of 512-byte sealed blocks |

Key entry (128 bytes): `0` type `0x4B`, `1` version 1, `2–3` zero, `4–7` keyGen, `8–11` entrySeq (grows by 1 per entry), `12–15` zero, `16–47` dataKey, `48–79` adminKey, `80–111` zero, `112–127` first 16 bytes of SHA-512 over bytes 0–111. Valid if byte 0 is `0x4B` and the check matches; the valid entry with the largest entrySeq wins. Bytes 4–127 are written before bytes 0–3.

Meta records (32 bytes, `RecordLog`): `0x01` CONFIRM, bytes 4–11 outingId; `0x02` LOST, bytes 4–5 cumulative lost count (u16). When the log is full: `clear()`, then append LOST with the current count and one CONFIRM per confirmed outing still in the store. Losing confirmations to a brown-out here only causes re-uploads, which the service ignores by outingId.

## Block (512 bytes)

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

Sealed with `K_out` of that keyGen, nonce `outingId(8) ‖ chunkIndex(4)`, AAD = bytes 0–31. Written bytes 4–511 first, bytes 0–3 last. All `0xFF` = free; byte 0 `0xFF` but not all `0xFF` = torn, skipped. Each chunk's plaintext starts with a KEY record (or is only the END, when it did not fit the previous chunk), so every block decodes on its own.

## Track format v1 (block plaintext)

One record per second of an outing, `utc_s` advancing by 1 per DELTA.

- **KEY** (20 bytes + strokes): `0` `0x01`; `1` flags (bit0 fix, bit1 rateValid, bit2 transport); `2–5` utc_s u32 (0 = unknown); `6–9` lat i32 (1e-7°); `10–13` lon i32 (1e-7°); `14–15` speed u16 (cm/s); `16` course u8 (deg × 256/360); `17` rate u8 (strokes/min × 2); `18` quality u8 (min(sats,15) << 4 | min(round(hdop × 2), 15)); `19` stroke count n (0–3); then n stroke offsets u8 (1/256 s into the second). Fields without a fix are 0.
- **DELTA** (1–9 bytes): head byte: bit7 = 1, bit6 fix, bit5 rateValid, bits0–1 stroke count n, bits2–4 = 0. If fix: dlat i8, dlon i8 (units of 1e-6° from the previous reconstructed position), speed u8 (0.05 m/s, saturating at 255), course u8, quality u8. If rateValid: rate u8. Then n stroke offsets u8.
- **END** (6 bytes): `0` `0x02`; `1` reason (1 quiet, 2 USB power, 3 low battery, 4 key change); `2–5` utc_s u32.

The encoder writes a KEY instead of a DELTA when: it is the first record of a chunk; `utc_s` is 0 or not the previous `utc_s` + 1; the second has a fix but the previous record had none; |dlat| or |dlon| > 127; 60 s have passed since the last KEY; the second is a transport point. The encoder tracks the decoder's reconstructed position, so deltas never drift.

## Sync protocol (GATT)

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
| `0x03` LIST | startIndex u16 | total u16, n u8 (≤ 11, and as many as fit the link), n × entry 20 | data |
| `0x04` READ | outingId u64, fromChunk u32 | (sent after the blocks) outingId u64, chunksSent u32 | data |
| `0x05` CONFIRM | outingId u64 | — | data |
| `0x10` CLAIM_BEGIN | phonePub 32 | tagPub 32 | unclaimed |
| `0x11` CLAIM_KEYS | sealed 84 | — | CLAIM_BEGIN in this session |
| `0x12` REKEY | nonce 12, sealed 84 | — | claimed |
| `0x13` RELEASE | — | — | admin |

- HELLO makes a new random challenge, clears the session's auth and cancels a running READ. AUTH spends the challenge (one attempt per HELLO). Admin auth also grants data. Disconnect clears the session.
- LIST entry: outingId u64, firstBlockSeq u32, blocks u16, keyGen u32, flags u8 (bit0 confirmed, bit1 closed, bit2 has END), `0`. Oldest first.
- READ streams the outing's blocks from `fromChunk`, in chunkIndex order, skipping overwritten chunks, on Data as frames `[chunkIndex u32][offset u16][bytes]`: each frame carries the next block bytes from `offset`, as many as the link allows (ATT MTU − 3 − 6, at most 238), so a block is 3 frames at MTU 247 and 3 at MTU 185 (176 + 176 + 160). The phone checks each block's tag and re-READs from the first bad chunk; a chunk still bad after a few READs is skipped (the outing shows a gap).
- LIST returns n = min(11, (ATT MTU − 3 − 5) / 20) entries per page: 11 at MTU 247, 8 at MTU 185.
- CONFIRM of the outing being recorded is BAD_REQUEST; of an unknown outing NOT_FOUND; repeating it is OK.
- CLAIM: the Tag makes a fresh X25519 secret per CLAIM_BEGIN (kept in RAM for the session). CLAIM_KEYS sealed = ChaChaPoly(`K_claim`, nonce 12 × `0x00`, AAD ASCII `tagvaa claim`, pt = dataKey ‖ adminKey ‖ keyGen u32).
- REKEY sealed = ChaChaPoly(`K_rekey` of the current adminKey, the given nonce, AAD = current keyGen u32, pt = newDataKey ‖ newAdminKey ‖ newKeyGen u32). Accepted only if it opens and newKeyGen > keyGen (else STALE_KEYGEN), so any team phone can carry an admin's re-key.
- RELEASE erases keys, blocks and meta: the Tag is unclaimed.
- After CLAIM_KEYS or REKEY succeeds, an outing being recorded ends with reason 4; after RELEASE it is dropped unwritten (the store is erased). All three clear the session's auth.
- CLAIM_KEYS and RELEASE erase the store before they answer: up to ~15 s on a Tag whose block region still holds another firmware, well under a second when it is blank. Wait 30 s or more for the response.

## Test vectors (computed with CryptoKit, 2026-12-06)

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

## How the app should use it

**Connecting.** Scan for the sync service UUID (iOS finds it in the background). Subscribe to
Control indications and Data notifications. Frames and LIST pages follow the link's MTU, so
nothing depends on the MTU iOS picks.

**One phone at a time.** While a phone's session is active (a request or a Data frame in the
last 15 s), other phones' requests get BUSY (8): try again later. After 15 s of quiet, the next
phone's request starts a new session (the old phone's auth is gone). The Tag disconnects a link
that does nothing for 30 s unless it listens to the cadence or the text stream, so phones never
keep the head unit from connecting: connect again for the next sync.

**Sync (any team phone, data key):**

1. HELLO. If `claimed` is 0, stop (or offer to claim). If `keyGen` is not one the app has keys
   for, fetch the team's keys from the service first; if the service has a newer pending
   re-key for this Tag, carry it now (REKEY, below).
2. AUTH with role 1 (data): `mac = HMAC-SHA512(K_auth_data, challenge ‖ phoneNonce ‖ 0x01)[0:32]`.
   One attempt per HELLO; on AUTH_FAILED, HELLO again.
3. LIST from index 0, then from `start + n` until `total` entries have arrived.
4. For each outing that is closed and not confirmed (oldest first): READ from chunk 0, or from
   the first chunk the service does not have yet. Collect Data frames until the READ response
   arrives (`chunksSent`). Reassemble each block from its frames; check its tag with `K_out`
   of the block's keyGen. On a gap or a bad tag, READ again from that chunk.
5. Upload the sealed blocks to the service unchanged (it stores ciphertext; the outingId and
   chunkIndex make re-uploads harmless).
6. After the service acknowledges the whole outing, CONFIRM it. The store is a ring: when it is
   full the oldest blocks are overwritten, confirmed or not, and an unconfirmed outing that loses
   its first block is counted in HELLO's `lostOutings`. Syncing oldest first keeps that from
   happening to outings the service does not have.

The outing being recorded (not closed) can be READ for a live view but not confirmed. A second
READ while one is running gets BUSY; HELLO or disconnecting cancels it.

**Claim (a new Tag, by an admin):** HELLO shows `claimed` 0. Make an X25519 key pair, send
CLAIM_BEGIN with the public key, get the Tag's public key, derive `K_claim`, and send
CLAIM_KEYS with the team's keys sealed under it. Save the claim (Tag id, keyGen) on the
service before sending CLAIM_KEYS, so a lost response never leaves a Tag with keys nobody has.
Claiming erases any outings left in the store. The claim is not authenticated: someone relaying
the Bluetooth link at that moment could take the team's keys. Accepted (the author, 2026-12-06):
it happens once, on land. After claiming, the app checks that AUTH with the team's keys works;
if not, the Tag got someone else's keys: `factory-reset` over USB and claim again. A relay that
passes the team's keys on and keeps a copy goes unnoticed.

Before AUTH, any phone in range sees HELLO (claimed, keyGen, store use, lost outings) and can
hold the sync session for `SESSION_HOLD_MS` at a time. Accepted (the author, 2026-12-06).

**Re-key (an admin removes a member):** the admin's app makes new keys, keyGen + 1, and seals
them with `K_rekey` of the current admin key and a random 12-byte nonce, AAD = the current
keyGen. The sealed request goes to the service; any team phone that next syncs the Tag sends
it as REKEY (no auth needed: only an admin could seal it). The Tag ends the outing it is
recording (reason 4) and seals the next one with the new key. Outings already stored keep their
keyGen, so the app keeps old data keys to open them. A replayed or older REKEY is refused.

**Release (an admin gives the Tag up):** HELLO, AUTH with role 2 (admin), RELEASE. Keys and
outings are erased. Without the admin key, the only way back is `factory-reset` over USB.

## USB commands (`m7_track`)

`status` (claimed, keyGen, outings, blocks used, lost, recording, mode, USB, battery, write
failures), `factory-reset` (erases keys and outings), `dfu` (bootloader). The button enters the
bootloader only with USB connected.

## Bench client

```
.venv/bin/pip install bleak cryptography
.venv/bin/python scripts/tag_sync.py claim --keys k.json     # new keys, keyGen 1
.venv/bin/python scripts/tag_sync.py list --keys k.json
.venv/bin/python scripts/tag_sync.py pull --keys k.json --out pulled/
.venv/bin/python scripts/tag_sync.py confirm --keys k.json <outingId>
.venv/bin/python scripts/tag_sync.py rekey --keys k.json     # keyGen + 1, old keys kept
.venv/bin/python scripts/tag_sync.py release --keys k.json
```

`k.json` holds the team's keys in clear: keep it private. Tests:
`.venv/bin/python -m unittest scripts/test_tag_sync.py` (the vectors above, a chunk from the C++
encoder, and the whole client against the firmware's sync port and engine in `test/host/tag_sim.cpp`).
