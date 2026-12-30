import concurrent.futures
import gzip
from pathlib import Path
import random
import subprocess
import tempfile
import unittest
import zlib
from examples.demo import sample

EXEC = Path("build/gr").resolve()


class ArchiveTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.plain, cls.compressed = sample()

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.src = self.root / "source.gz"
        self.src.write_bytes(self.compressed)
        self.out = self.root / "sidecar"
        self.trace = self.root / "trace"
        self.trace.write_text("0 50 980003 1200000 1200000 341788")
        self.cmd("build", self.src, self.trace, self.out, 8, "auto")

    def cmd(self, *args, ok=True):
        r = subprocess.run([EXEC, *map(str, args)], capture_output=True)
        self.assertEqual(r.returncode, 0 if ok else 2, r.stderr)
        return r.stdout

    def points(self):
        return list(
            map(
                int,
                self.cmd("audit", self.src, self.out)
                .split(b"Decoded starts")[1]
                .split(),
            )
        )

    def verify(self, start, n):
        self.assertEqual(
            self.cmd("read", self.src, self.out, start, n),
            self.plain[start : start + n],
        )

    def test_every_restart(self):
        for x in self.points():
            for d in (-1, 0, 1):
                self.verify(x + d, 10000)
        self.verify(len(self.plain), 0)
        self.verify(0, len(self.plain))
        self.verify(self.points()[0], len(self.plain) - self.points()[0])

    def test_one_loss(self):
        good = self.out.read_bytes()
        points = self.points()
        limit = int.from_bytes(good[20:24], "little")
        for i, x in enumerate(points):
            broken = bytearray(good)
            broken[28 + 32784 * i + 100] ^= 1
            self.out.write_bytes(broken)
            remaining = self.points()
            self.assertEqual(remaining, points[:i] + points[i + 1 :])
            cuts = [0] + remaining + [len(self.plain)]
            self.assertLessEqual(max(b - a for a, b in zip(cuts, cuts[1:])), limit)
            self.verify(x, 123)
            self.verify(cuts[i + 1] - 1, 1)

    def test_reject_damage(self):
        good = self.out.read_bytes()
        twice = bytearray(good)
        twice[28] ^= 1
        twice[28 + 32784] ^= 1
        for contents in (twice, good[:10], good[:-1], b"a" + good[1:]):
            self.out.write_bytes(contents)
            self.cmd("audit", self.src, self.out, ok=False)
        self.out.write_bytes(good)
        self.src.write_bytes(self.compressed[:-1] + b"x")
        self.cmd("read", self.src, self.out, 10, 5, ok=False)

    def test_validation(self):
        for start, length in [(-1, 10), (0, 2**32), (len(self.plain), 1), ("3x", 1)]:
            self.cmd("read", self.src, self.out, start, length, ok=False)
        for bad in ("", "3.2", "-42", "4000000000"):
            self.trace.write_text(bad)
            self.cmd(
                "build", self.src, self.trace, self.root / "new", 2, "auto", ok=False
            )
        for data in (
            self.compressed[:-2],
            self.compressed * 2,
            gzip.compress(b""),
            b"trash",
        ):
            self.src.write_bytes(data)
            self.cmd("scan", self.src, ok=False)

    def test_concurrent_publication(self):
        target = self.root / "shared"

        def build(_):
            return subprocess.run(
                [EXEC, "build", self.src, self.trace, target, "4", "auto"],
                capture_output=True,
            ).returncode

        with concurrent.futures.ThreadPoolExecutor(4) as pool:
            self.assertEqual(sorted(pool.map(build, range(4))), [0, 2, 2, 2])
        self.cmd("audit", self.src, target)
        self.assertFalse(list(self.root.glob("shared.tmp.*")))

    def test_different_encoders(self):
        rng = random.Random(27)
        self.trace.write_text("0 20 42")
        for level in (0, 1, 6, 9):
            raw = rng.randbytes(250000) + b"b" * 80000
            encoder = zlib.compressobj(level, wbits=31)
            data = encoder.compress(raw[:1100]) + encoder.flush(zlib.Z_BLOCK)
            data += encoder.compress(raw[1100:]) + encoder.flush()
            self.src.write_bytes(data)
            self.out.unlink()
            count = int(self.cmd("scan", self.src).split(b"candidates ")[1].split()[0])
            self.cmd("build", self.src, self.trace, self.out, count, "auto")
            for x in self.points():
                self.assertEqual(
                    self.cmd("read", self.src, self.out, x, len(raw) - x), raw[x:]
                )

    def test_single_block(self):
        self.src.write_bytes(gzip.compress(b"tiny"))
        self.trace.write_text("0 3")
        self.out.unlink()
        self.cmd("build", self.src, self.trace, self.out, 0, 4)
        self.assertEqual(self.cmd("read", self.src, self.out, 0, 4), b"tiny")
        self.cmd("build", self.src, self.trace, self.root / "few", 1, 4, ok=False)
