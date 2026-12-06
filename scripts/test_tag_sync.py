"""Tests for scripts/tag_sync.py: the CryptoKit vectors of docs/tag_protocol.md and a decode of the
chunk that test/host/track_codec_test.cpp writes (compared with that test's own decode).

Run: .venv/bin/python -m unittest scripts/test_tag_sync.py
"""
import argparse
import asyncio
import contextlib
import csv
import io
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tag_sync as ts  # noqa: E402

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
FIXTURES = os.path.join(ROOT, "test", "host", "fixtures")
DATA_KEY = bytes(range(0x00, 0x20))
ADMIN_KEY = bytes(range(0x20, 0x40))
CHALLENGE = bytes(range(0xA0, 0xB0))
PHONE_NONCE = bytes(range(0xB0, 0xC0))
H = bytes.fromhex


class Vectors(unittest.TestCase):
    def test_rfc8439(self):
        text = (b"Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, "
                b"sunscreen would be it.")
        sealed = ts.seal(bytes(range(0x80, 0xA0)), H("070000004041424344454647"), text, H("50515253c0c1c2c3c4c5c6c7"))
        self.assertEqual(sealed[-16:], H("1ae10b594f09e26a7e902ecbd0600691"))
        self.assertEqual(sealed[:16], H("d31a8d34648e60db7b86afbc53ef7ec2"))

    def test_derived_keys(self):
        self.assertEqual(ts.derive(DATA_KEY, ts.INFO_OUTING),
                         H("a7a9e4474c15bc48461115347c3e8dd4c220adb84743754260b21b649784dcfe"))
        self.assertEqual(ts.derive(DATA_KEY, ts.INFO_AUTH),
                         H("f1b0901178443c707ebd35427fce7da4cd5b018db1fca58f8807befd8d131ad5"))
        self.assertEqual(ts.derive(ADMIN_KEY, ts.INFO_ADMIN),
                         H("3d3a1817cd7261c9a4f18c2fe10d3ea855f0aec665a01de7edddf3d105a806ab"))
        self.assertEqual(ts.derive(ADMIN_KEY, ts.INFO_REKEY),
                         H("2c8e9800beda74103a5a3d05b4ad1335aafda93b36ff8a343392cd601ad46842"))

    def test_auth_macs(self):
        self.assertEqual(ts.auth_mac(ts.derive(DATA_KEY, ts.INFO_AUTH), CHALLENGE, PHONE_NONCE, 1),
                         H("a19d5e63f6e6a567a0aeee5e3a21d7d9617e3ebd7ac94b7d3542705b85009df5"))
        self.assertEqual(ts.auth_mac(ts.derive(ADMIN_KEY, ts.INFO_ADMIN), CHALLENGE, PHONE_NONCE, 2),
                         H("aa8d5ffe202f74c16021ce3cfb980d3effafd916f251db8ab92856fbe7feb7ab"))

    def test_block(self):
        header = H("a701010007000000010000008877665544332211020000000400000000000000")
        block = header + ts.seal(ts.derive(DATA_KEY, ts.INFO_OUTING), H("887766554433221102000000"), H("10203040"),
                                 header)
        self.assertEqual(block[32:36], H("3d3daf47"))
        self.assertEqual(block[36:52], H("24fa7be978eb2cb87c67bcd05faac2f8"))
        full = header + block[32:36] + b"\xff" * (496 - 36) + block[36:52]
        self.assertEqual(len(full), 512)
        info, pt = ts.open_block(full, {1: DATA_KEY})
        self.assertEqual(pt, H("10203040"))
        self.assertEqual((info["seq"], info["keyGen"], info["outingId"], info["chunk"], info["flags"]),
                         (7, 1, 0x1122334455667788, 2, 1))

    def test_claim(self):
        alice = H("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a")
        bob_pub = H("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f")
        sealed = ts.claim_sealed(alice, bob_pub, DATA_KEY, ADMIN_KEY, 1)
        self.assertEqual(sealed, H("7615be6432889f5c58e4c3d75f16ef8798e0e01aff6b5541ce6161653679c9fc8e13d0317ef712b2de7b2abf82e2418"
                                   "3c7a5070cd8582e5e416a27b855f122c0cf2d0e6fc3032d13b77a1fe6c19f45e709a3b564"))
        self.assertEqual(ts.public_key(alice), H("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a"))

    def test_rekey(self):
        sealed = ts.rekey_sealed(ADMIN_KEY, 1, bytes(range(0xC0, 0xCC)), bytes(range(0x40, 0x60)),
                                 bytes(range(0x60, 0x80)), 2)
        self.assertEqual(sealed, H("be096225897bbb1124c74ea59d1424d8e1943ca899827c24c4c30b5f97b1359181dcacb1f755fe8abe93e6f6f826b88"
                                   "a90935469ba7481008e6cd4f9ada0e84f5c8b6fc2c447d5fd5631ef95faedd791cf199c52"))


class Frames(unittest.TestCase):
    def test_reassemble(self):
        block = bytes(i % 251 for i in range(512))
        frames = []
        for chunk in (4, 5):
            off = 0
            while off < 512:
                n = min(176, 512 - off)
                frames.append(struct.pack("<IH", chunk, off) + block[off:off + n])
                off += n
        blocks = ts.reassemble(frames)
        self.assertEqual([c for c, _ in blocks], [4, 5])
        self.assertTrue(all(b == block for _, b in blocks))
        with self.assertRaises(ValueError):
            ts.reassemble(frames[:2] + frames[3:])


class Track(unittest.TestCase):
    def test_buoy_turn_fixture(self):
        with open(os.path.join(FIXTURES, "buoy_turn_chunk.bin"), "rb") as f:
            points, end = ts.decode_chunk(f.read())
        with open(os.path.join(FIXTURES, "buoy_turn_chunk.csv")) as f:
            rows = list(csv.DictReader(f))
        self.assertIsNone(end)
        self.assertEqual(len(points), len(rows))
        for p, r in zip(points, rows):
            self.assertEqual(p["utc"], int(r["utc"]))
            self.assertEqual(p["fix"], r["fix"] == "1")
            self.assertAlmostEqual(p["lat"], float(r["lat"]), delta=1e-7)
            self.assertAlmostEqual(p["lon"], float(r["lon"]), delta=1e-7)
            self.assertAlmostEqual(p["speed_ms"], float(r["speed_ms"]), delta=0.006)
            self.assertAlmostEqual(p["course_deg"], float(r["course_deg"]), delta=1e-4)
            self.assertEqual(p["sats"], int(r["sats"]))
            self.assertAlmostEqual(p["hdop"], float(r["hdop"]), delta=1e-6)
            self.assertEqual(p["rate"], float(r["rate"]) if r["rate_valid"] == "1" else None)
            self.assertEqual(len(p["stroke_at"]), int(r["strokes"]))
            self.assertEqual([round(x * 256) for x in p["stroke_at"][:1]], [int(r["stroke_at"])] if p["stroke_at"] else [])
            self.assertEqual(p["transport"], r["transport"] == "1")

    def test_end_and_errors(self):
        key = struct.pack("<BBIiiHBBBB", 1, 3, 1765000000, -129700000, -385100000, 200, 64, 120, 0x92, 0)
        delta = bytes([0x80 | 0x40 | 0x20, 3, 0xFD, 40, 64, 0x92, 120])
        end = struct.pack("<BBI", 2, 1, 1765000002)
        points, e = ts.decode_chunk(key + delta + end)
        self.assertEqual(len(points), 2)
        self.assertEqual(e, (1, 1765000002))
        self.assertAlmostEqual(points[1]["lat"], -12.97 + 3e-6, delta=1e-9)
        self.assertAlmostEqual(points[1]["lon"], -38.51 - 3e-6, delta=1e-9)
        self.assertEqual(points[1]["utc"], 1765000001)
        with self.assertRaises(ValueError):
            ts.decode_chunk(delta)
        with self.assertRaises(ValueError):
            ts.decode_chunk((key + delta)[:-1])


def build_tag_sim():
    """Compiles test/host/tag_sim.cpp (its header has the command) and returns the binary's path."""
    with open(os.path.join(ROOT, "test", "host", "tag_sim.cpp")) as f:
        cmds = [line[3:].strip() for line in f if line.startswith("// cc ") or line.startswith("// c++ ")]
    for cmd in cmds:
        subprocess.run(cmd, shell=True, cwd=ROOT, check=True)
    return os.path.join(ROOT, ".pio", "tag_sim")


class SimClient:
    """Stands in for BleakClient: Control writes go to tag_sim, its replies come back as callbacks."""

    def __init__(self, proc):
        self.proc = proc
        self.callbacks = {}

    def send(self, line):
        self.proc.stdin.write(line + "\n")
        self.proc.stdin.flush()
        out = []
        while (reply := self.proc.stdout.readline().strip()) != ".":
            out.append((reply[0], bytes.fromhex(reply[2:])))
        return out

    async def start_notify(self, uuid, callback):
        self.callbacks[uuid] = callback

    async def write_gatt_char(self, uuid, data, response=True):
        for kind, payload in self.send("W " + bytes(data).hex()):
            self.callbacks[ts.CONTROL if kind == "I" else ts.DATA](None, bytearray(payload))

    async def disconnect(self):
        self.send("D")


class EndToEnd(unittest.TestCase):
    """tag_sync.py against the firmware's sync engine, block store and recorder (bench Step 3 without a Tag)."""

    @classmethod
    def setUpClass(cls):
        if not shutil.which("c++") or not shutil.which("cc"):
            raise unittest.SkipTest("no C/C++ compiler")
        cls.sim = build_tag_sim()

    def setUp(self):
        self.proc = subprocess.Popen([self.sim], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.client = SimClient(self.proc)
        self.dir = tempfile.mkdtemp()
        self.keys = os.path.join(self.dir, "k.json")
        self.real_connect = ts.connect

        async def connect(args):
            s = ts.Session(self.client)
            await s.start()
            return s

        ts.connect = connect

    def tearDown(self):
        ts.connect = self.real_connect
        self.proc.stdin.close()
        self.proc.wait()
        shutil.rmtree(self.dir)

    def run_cmd(self, cmd, *ids, all=False):
        args = argparse.Namespace(cmd=cmd, ids=list(ids), keys=self.keys, out=self.dir, all=all, name=None,
                                  address=None)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            asyncio.run(ts.run(args))
        return out.getvalue()

    def listed(self):
        rows = [line.split() for line in self.run_cmd("list").splitlines()[2:]]
        return [(r[0], int(r[1]), r[4:]) for r in rows]

    def rows(self, outing):
        with open(os.path.join(self.dir, f"outing_{outing}.csv")) as f:
            return list(csv.DictReader(f))

    def test_claim_pull_confirm_rekey_release(self):
        self.run_cmd("claim")
        self.assertEqual(sorted(ts.load_keys(self.keys)), [1])
        with self.assertRaises(ts.TagError):
            self.run_cmd("claim")  # the keys file exists
        self.client.send("R 300")
        [(a, gen, flags)] = self.listed()
        self.assertEqual((gen, flags), (1, ["0", "1", "1"]))
        self.client.send("M 182")  # an iPhone-sized link
        self.run_cmd("pull")
        rows = self.rows(a)
        self.assertEqual(len(rows), 300)
        self.assertEqual(rows[0]["lat"], "-12.9700000")
        self.assertAlmostEqual(float(rows[-1]["lat"]), -12.97 + 3 * 299 / 111320, delta=2e-6)
        self.assertTrue(all(r["rate"] == "60.0" and r["strokes"] == "1" and r["stroke_at"] == "0.250" for r in rows))
        self.assertEqual([int(rows[i + 1]["utc"]) - int(rows[i]["utc"]) for i in range(299)], [1] * 299)

        self.run_cmd("confirm", a)
        self.assertEqual(self.listed()[0][2], ["1", "1", "1"])
        os.remove(os.path.join(self.dir, f"outing_{a}.csv"))
        self.run_cmd("pull")  # confirmed outings are skipped
        self.assertFalse(os.path.exists(os.path.join(self.dir, f"outing_{a}.csv")))

        self.run_cmd("rekey")
        self.assertEqual(sorted(ts.load_keys(self.keys)), [1, 2])
        self.client.send("R 120")
        listed = self.listed()
        self.assertEqual([gen for _, gen, _ in listed], [1, 2])
        self.client.send("M 244")
        self.run_cmd("pull", all=True)
        self.assertEqual((len(self.rows(listed[0][0])), len(self.rows(listed[1][0]))), (300, 120))

        self.run_cmd("release")
        with self.assertRaises(ts.TagError):
            self.run_cmd("list")  # not claimed
        self.assertEqual(self.client.send("W 01")[0][1][:2], bytes([0x81, 0]))


if __name__ == "__main__":
    unittest.main()
