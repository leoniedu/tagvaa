"""Bench client for the Tag's sync service (docs/tag_protocol.md): claim, list, pull, confirm, rekey, release.

Team keys live in a JSON file (--keys), one entry per key generation, so outings sealed before a
re-key still open. Keep it private: it is the team's data and admin key.

Usage (.venv/bin/python scripts/tag_sync.py ...):
  claim   --keys k.json            new team keys (keyGen 1), sent to an unclaimed Tag
  list    --keys k.json            outings on the Tag
  pull    --keys k.json [--out D] [--all] [ID ...]
                                   decrypt outings to D/outing_<id>.csv (default: unconfirmed, closed)
  confirm --keys k.json ID ...     mark outings as safely uploaded (the Tag may then overwrite them)
  rekey   --keys k.json            new keys, keyGen + 1 (sealed with the admin key; data auth is enough)
  release --keys k.json            erase keys and outings (admin auth)
Options: --name "tagvaa xxxx" or --address to pick a Tag; otherwise the first one advertising sync.
"""
import argparse
import asyncio
import hashlib
import hmac
import json
import os
import struct
import sys

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey, X25519PublicKey
from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305
from cryptography.hazmat.primitives.kdf.hkdf import HKDF

SYNC_SERVICE = "5a1d0001-7c4e-4f0b-9b8e-74616776610a"
CONTROL = "5a1d0002-7c4e-4f0b-9b8e-74616776610a"
DATA = "5a1d0003-7c4e-4f0b-9b8e-74616776610a"

INFO_OUTING = b"tagvaa outing v1"
INFO_AUTH = b"tagvaa auth v1"
INFO_ADMIN = b"tagvaa admin v1"
INFO_REKEY = b"tagvaa rekey v1"
INFO_CLAIM = b"tagvaa claim v1"
AAD_CLAIM = b"tagvaa claim"

HELLO, AUTH, LIST, READ, CONFIRM = 0x01, 0x02, 0x03, 0x04, 0x05
CLAIM_BEGIN, CLAIM_KEYS, REKEY, RELEASE = 0x10, 0x11, 0x12, 0x13
ROLE_DATA, ROLE_ADMIN = 1, 2
STATUS = ["OK", "BAD_REQUEST", "NOT_AUTHENTICATED", "AUTH_FAILED", "NOT_CLAIMED", "ALREADY_CLAIMED", "NOT_FOUND",
          "STALE_KEYGEN", "BUSY", "STORE_ERROR"]
END_REASON = {1: "quiet", 2: "usb_power", 3: "low_battery", 4: "key_change"}

BLOCK_SIZE, BLOCK_HEADER, BLOCK_PT_MAX, BLOCK_TAG_AT = 512, 32, 464, 496
KEY_RECORD, END_RECORD, KEY_SIZE = 0x01, 0x02, 20


# --- crypto -------------------------------------------------------------------------------------

def derive(ikm, info):
    """HKDF-SHA512, empty salt, 32 bytes."""
    return HKDF(algorithm=hashes.SHA512(), length=32, salt=None, info=info).derive(ikm)


def seal(key, nonce, pt, aad):
    """ChaCha20-Poly1305 (RFC 8439): ciphertext followed by the 16-byte tag."""
    return ChaCha20Poly1305(key).encrypt(nonce, pt, aad)


def auth_mac(k_auth, challenge, phone_nonce, role):
    return hmac.new(k_auth, challenge + phone_nonce + bytes([role]), hashlib.sha512).digest()[:32]


def public_key(secret):
    return X25519PrivateKey.from_private_bytes(secret).public_key().public_bytes(
        serialization.Encoding.Raw, serialization.PublicFormat.Raw)


def claim_sealed(phone_secret, tag_pub, data_key, admin_key, key_gen):
    shared = X25519PrivateKey.from_private_bytes(phone_secret).exchange(X25519PublicKey.from_public_bytes(tag_pub))
    k_claim = derive(shared + tag_pub + public_key(phone_secret), INFO_CLAIM)
    return seal(k_claim, bytes(12), data_key + admin_key + struct.pack("<I", key_gen), AAD_CLAIM)


def rekey_sealed(admin_key, key_gen, nonce, new_data, new_admin, new_gen):
    return seal(derive(admin_key, INFO_REKEY), nonce, new_data + new_admin + struct.pack("<I", new_gen),
                struct.pack("<I", key_gen))


def open_block(block, data_keys):
    """Checks and decrypts one 512-byte block. data_keys: {keyGen: dataKey}. Returns (header info, plaintext)."""
    if len(block) != BLOCK_SIZE or block[0] != 0xA7 or block[1] != 1:
        raise ValueError("not a version 1 block")
    seq, key_gen, outing_id, chunk, pt_len = struct.unpack_from("<IIQIH", block, 4)
    if not 0 < pt_len <= BLOCK_PT_MAX:
        raise ValueError(f"bad ptLen {pt_len}")
    if key_gen not in data_keys:
        raise ValueError(f"no key for keyGen {key_gen}")
    ct = block[BLOCK_HEADER:BLOCK_HEADER + pt_len] + block[BLOCK_TAG_AT:]
    try:
        pt = ChaCha20Poly1305(derive(data_keys[key_gen], INFO_OUTING)).decrypt(block[12:24], ct, block[:BLOCK_HEADER])
    except Exception:
        raise ValueError(f"chunk {chunk}: tag mismatch") from None
    info = {"seq": seq, "keyGen": key_gen, "outingId": outing_id, "chunk": chunk, "flags": block[2]}
    return info, pt


# --- Data frames and the track format ---------------------------------------------------------

def reassemble(frames):
    """Frames [chunkIndex u32][offset u16][bytes] → [(chunkIndex, 512-byte block)]. A gap raises ValueError."""
    blocks, chunk, buf = [], None, b""
    for f in frames:
        c, off = struct.unpack_from("<IH", f)
        if off == 0 and not buf:
            chunk = c
        elif c != chunk or off != len(buf):
            raise ValueError(f"frame gap at chunk {c} offset {off}")
        buf += f[6:]
        if len(buf) > BLOCK_SIZE:
            raise ValueError(f"chunk {c} longer than a block")
        if len(buf) == BLOCK_SIZE:
            blocks.append((chunk, buf))
            buf = b""
    if buf:
        raise ValueError(f"chunk {chunk} incomplete")
    return blocks


def decode_chunk(pt):
    """Track format v1 → (points, end); end is (reason, utc_s) or None. Malformed input raises ValueError."""
    points, end = [], None
    seen_key, prev_fix, prev_utc, ref_lat, ref_lon = False, False, 0, 0, 0
    i, n = 0, len(pt)
    while i < n:
        head = pt[i]
        p = {"fix": False, "lat": 0.0, "lon": 0.0, "speed_ms": 0.0, "course_deg": 0.0, "sats": 0, "hdop": 0.0,
             "rate": None, "transport": False}
        if head == KEY_RECORD:
            if n - i < KEY_SIZE:
                raise ValueError("truncated KEY")
            flags, utc, lat, lon, speed, course, rate, quality, strokes = struct.unpack_from("<BIiiHBBBB", pt, i + 1)
            if strokes > 3:
                raise ValueError("KEY with more than 3 strokes")
            p["fix"], p["transport"], p["utc"] = bool(flags & 1), bool(flags & 4), utc
            if p["fix"]:
                ref_lat, ref_lon = lat, lon
                p.update(speed_ms=speed / 100, course_deg=course * 360 / 256, sats=quality >> 4, hdop=(quality & 15) / 2)
            if flags & 2:
                p["rate"] = rate / 2
            i += KEY_SIZE
            seen_key = True
        elif head & 0x80:
            strokes, fix, rate_valid = head & 3, bool(head & 0x40), bool(head & 0x20)
            length = 1 + (5 if fix else 0) + (1 if rate_valid else 0) + strokes
            if not seen_key or head & 0x1C or prev_utc == 0 or (fix and not prev_fix):
                raise ValueError(f"DELTA not allowed at byte {i}")
            if n - i < length:
                raise ValueError("truncated DELTA")
            d = i + 1
            p["fix"], p["utc"] = fix, prev_utc + 1
            if fix:
                dlat, dlon, speed, course, quality = struct.unpack_from("<bbBBB", pt, d)
                ref_lat += 10 * dlat
                ref_lon += 10 * dlon
                p.update(speed_ms=speed * 0.05, course_deg=course * 360 / 256, sats=quality >> 4, hdop=(quality & 15) / 2)
                d += 5
            if rate_valid:
                p["rate"] = pt[d] / 2
            i += length - strokes
        elif head == END_RECORD:
            if n - i != 6:
                raise ValueError("END is not the last record")
            end = (pt[i + 1], struct.unpack_from("<I", pt, i + 2)[0])
            break
        else:
            raise ValueError(f"unknown record 0x{head:02x} at byte {i}")
        p["stroke_at"] = [b / 256 for b in pt[i:i + strokes]]
        i += strokes
        if p["fix"]:
            p["lat"], p["lon"] = ref_lat / 1e7, ref_lon / 1e7
        prev_utc, prev_fix = p["utc"], p["fix"]
        points.append(p)
    return points, end


CSV_HEADER = "utc,lat,lon,speed_ms,course_deg,sats,hdop,rate,strokes,stroke_at,transport\n"


def csv_row(p):
    pos = f"{p['lat']:.7f},{p['lon']:.7f},{p['speed_ms']:.2f},{p['course_deg']:.1f},{p['sats']},{p['hdop']:.1f}" \
        if p["fix"] else ",,,,,"
    rate = "" if p["rate"] is None else f"{p['rate']:.1f}"
    strokes = ";".join(f"{s:.3f}" for s in p["stroke_at"])
    return f"{p['utc']},{pos},{rate},{len(p['stroke_at'])},{strokes},{int(p['transport'])}\n"


# --- keys file ----------------------------------------------------------------------------------

def load_keys(path):
    with open(path) as f:
        gens = json.load(f)["generations"]
    return {int(g): (bytes.fromhex(k["data"]), bytes.fromhex(k["admin"])) for g, k in gens.items()}


def save_keys(path, keys):
    tmp = path + ".tmp"
    with open(os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "w") as f:
        json.dump({"generations": {str(g): {"data": d.hex(), "admin": a.hex()} for g, (d, a) in sorted(keys.items())}},
                  f, indent=2)
    os.replace(tmp, path)


# --- Bluetooth ---------------------------------------------------------------------------------

class TagError(Exception):
    pass


class Session:
    def __init__(self, client):
        self.client = client
        self.responses = asyncio.Queue()
        self.frames = []
        self.hello = None

    async def start(self):
        await self.client.start_notify(CONTROL, lambda _, d: self.responses.put_nowait(bytes(d)))
        await self.client.start_notify(DATA, lambda _, d: self.frames.append(bytes(d)))

    async def request(self, op, payload=b"", timeout=10.0, ok=(0,)):
        await self.client.write_gatt_char(CONTROL, bytes([op]) + payload, response=True)
        while True:
            try:
                r = await asyncio.wait_for(self.responses.get(), timeout)
            except asyncio.TimeoutError:
                raise TagError(f"op 0x{op:02x}: no response in {timeout:.0f} s") from None
            if r[0] == op | 0x80:
                break
        if r[1] not in ok:
            name = STATUS[r[1]] if r[1] < len(STATUS) else str(r[1])
            raise TagError(f"op 0x{op:02x}: {name}")
        return r[1], r[2:]

    async def do_hello(self):
        _, p = await self.request(HELLO)
        proto, fw, tag_id, claimed, key_gen, challenge, used, total, lost = struct.unpack("<BH6sBI16sHHH", p)
        self.hello = {"proto": proto, "fw": fw, "tagId": tag_id[::-1].hex(":"), "claimed": bool(claimed),
                      "keyGen": key_gen, "challenge": challenge, "blocksUsed": used, "blocksTotal": total, "lost": lost}
        return self.hello

    async def auth(self, keys, role):
        h = await self.do_hello()
        if not h["claimed"]:
            raise TagError("the Tag is not claimed")
        if h["keyGen"] not in keys:
            raise TagError(f"the Tag is at keyGen {h['keyGen']}; the keys file has {sorted(keys)}")
        data_key, admin_key = keys[h["keyGen"]]
        k = derive(data_key, INFO_AUTH) if role == ROLE_DATA else derive(admin_key, INFO_ADMIN)
        nonce = os.urandom(16)
        await self.request(AUTH, bytes([role]) + nonce + auth_mac(k, h["challenge"], nonce, role))
        return h

    async def outings(self):
        out, start = [], 0
        while True:
            _, p = await self.request(LIST, struct.pack("<H", start))
            total, n = struct.unpack_from("<HB", p)
            for j in range(n):
                oid, first, blocks, key_gen, flags = struct.unpack_from("<QIHIBx", p, 3 + 20 * j)
                out.append({"outingId": oid, "firstBlockSeq": first, "blocks": blocks, "keyGen": key_gen,
                            "confirmed": bool(flags & 1), "closed": bool(flags & 2), "hasEnd": bool(flags & 4)})
            start += n
            if n == 0 or start >= total:
                return out

    async def read(self, outing_id, from_chunk):
        self.frames = []
        _, p = await self.request(READ, struct.pack("<QI", outing_id, from_chunk), timeout=120.0)
        _, sent = struct.unpack("<QI", p)
        await asyncio.sleep(0.2)  # let the last notifications land
        return sent, list(self.frames)


async def connect(args):
    from bleak import BleakClient, BleakScanner

    if args.address:
        device = args.address
    else:
        found = await BleakScanner.discover(timeout=8, return_adv=True)
        matches = [(d, a) for d, a in found.values()
                   if SYNC_SERVICE in [u.lower() for u in a.service_uuids]
                   and (not args.name or (a.local_name or "") == args.name)]
        if not matches:
            raise TagError("no Tag advertising the sync service found")
        device, adv = max(matches, key=lambda m: m[1].rssi)
        print(f"# {adv.local_name or device.address}, rssi {adv.rssi} dBm", file=sys.stderr)
    client = BleakClient(device)
    await client.connect()
    s = Session(client)
    await s.start()
    return s


async def pull_outing(s, o, keys, out_dir):
    data_keys = {g: d for g, (d, _) in keys.items()}
    blocks, end, from_chunk = {}, None, 0
    for attempt in range(3):
        sent, frames = await s.read(o["outingId"], from_chunk)
        bad = None
        try:
            got = reassemble(frames)
        except ValueError as e:
            print(f"#   {e}; re-reading", file=sys.stderr)
            got = []
            bad = from_chunk
        for chunk, block in got:
            try:
                info, pt = open_block(block, data_keys)
                if info["outingId"] != o["outingId"] or info["chunk"] != chunk:
                    raise ValueError(f"chunk {chunk}: header does not match")
                blocks[chunk] = decode_chunk(pt)
            except ValueError as e:
                print(f"#   {e}; re-reading", file=sys.stderr)
                bad = chunk
                break
        if bad is None and len(got) == sent:
            break
        from_chunk = bad if bad is not None else (max(blocks) + 1 if blocks else from_chunk)
    else:
        raise TagError(f"outing {o['outingId']:016x}: blocks still bad after 3 reads")
    path = os.path.join(out_dir, f"outing_{o['outingId']:016x}.csv")
    rows = 0
    with open(path, "w") as f:
        f.write(CSV_HEADER)
        for chunk in sorted(blocks):
            points, e = blocks[chunk]
            for p in points:
                f.write(csv_row(p))
            rows += len(points)
            end = e or end
    gaps = o["blocks"] != len(blocks) or (blocks and max(blocks) + 1 != len(blocks))
    why = f"end {END_REASON.get(end[0], end[0])} at {end[1]}" if end else "no END"
    print(f"{path}: {rows} rows, {len(blocks)} blocks{' (some overwritten)' if gaps else ''}, {why}")


async def run(args):
    if args.cmd == "claim" and os.path.exists(args.keys):
        raise TagError(f"{args.keys} exists: claim makes new keys and will not overwrite it")
    keys = load_keys(args.keys) if args.cmd != "claim" else None
    s = await connect(args)
    try:
        if args.cmd == "claim":
            h = await s.do_hello()
            if h["claimed"]:
                raise TagError("the Tag is already claimed (release it, or factory-reset over USB)")
            secret = X25519PrivateKey.generate().private_bytes(
                serialization.Encoding.Raw, serialization.PrivateFormat.Raw, serialization.NoEncryption())
            _, tag_pub = await s.request(CLAIM_BEGIN, public_key(secret))
            data_key, admin_key = os.urandom(32), os.urandom(32)
            save_keys(args.keys, {1: (data_key, admin_key)})  # before sending: never a claimed Tag with lost keys
            # the Tag erases its store first: up to ~15 s on a Tag that held other firmware
            await s.request(CLAIM_KEYS, claim_sealed(secret, tag_pub, data_key, admin_key, 1), timeout=60.0)
            print(f"claimed Tag {h['tagId']} with keyGen 1; keys in {args.keys}")
        elif args.cmd == "list":
            h = await s.auth(keys, ROLE_DATA)
            print(f"# Tag {h['tagId']} fw 0x{h['fw']:04x} keyGen {h['keyGen']} blocks {h['blocksUsed']}/"
                  f"{h['blocksTotal']} lost {h['lost']}")
            print("outingId          keyGen blocks firstSeq confirmed closed end")
            for o in await s.outings():
                print(f"{o['outingId']:016x} {o['keyGen']:6} {o['blocks']:6} {o['firstBlockSeq']:8} "
                      f"{int(o['confirmed']):9} {int(o['closed']):6} {int(o['hasEnd']):3}")
        elif args.cmd == "pull":
            await s.auth(keys, ROLE_DATA)
            want = {int(x, 16) for x in args.ids}
            os.makedirs(args.out, exist_ok=True)
            for o in await s.outings():
                if want and o["outingId"] not in want:
                    continue
                if not want and not args.all and (o["confirmed"] or not o["closed"]):
                    continue
                if o["keyGen"] not in keys:
                    print(f"# {o['outingId']:016x}: no key for keyGen {o['keyGen']}, skipped", file=sys.stderr)
                    continue
                try:
                    await pull_outing(s, o, keys, args.out)
                except TagError as e:
                    print(f"# {e}; skipped", file=sys.stderr)
        elif args.cmd == "confirm":
            await s.auth(keys, ROLE_DATA)
            for x in args.ids:
                await s.request(CONFIRM, struct.pack("<Q", int(x, 16)))
                print(f"confirmed {int(x, 16):016x}")
        elif args.cmd == "rekey":
            h = await s.auth(keys, ROLE_DATA)
            gen = h["keyGen"]
            new_data, new_admin = os.urandom(32), os.urandom(32)
            keys[gen + 1] = (new_data, new_admin)
            save_keys(args.keys, keys)
            await s.request(REKEY, (nonce := os.urandom(12)) +
                            rekey_sealed(keys[gen][1], gen, nonce, new_data, new_admin, gen + 1))
            print(f"re-keyed Tag {h['tagId']}: keyGen {gen} -> {gen + 1}")
        elif args.cmd == "release":
            h = await s.auth(keys, ROLE_ADMIN)
            await s.request(RELEASE, timeout=60.0)  # erases the store
            print(f"released Tag {h['tagId']}: keys and outings erased")
    finally:
        await s.client.disconnect()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=["claim", "list", "pull", "confirm", "rekey", "release"])
    ap.add_argument("ids", nargs="*", help="outing ids (hex) for pull and confirm")
    ap.add_argument("--keys", required=True, help="team keys JSON file")
    ap.add_argument("--out", default=".", help="directory for pulled CSVs")
    ap.add_argument("--all", action="store_true", help="pull confirmed and open outings too")
    ap.add_argument("--name", help='Tag name, e.g. "tagvaa 1a2b"')
    ap.add_argument("--address", help="Tag address (or macOS identifier)")
    args = ap.parse_args()
    if args.cmd == "confirm" and not args.ids:
        ap.error("confirm needs outing ids")
    try:
        asyncio.run(run(args))
    except TagError as e:
        sys.exit(f"error: {e}")


if __name__ == "__main__":
    main()
