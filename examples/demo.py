"""Deterministic telemetry with varied DEFLATE boundaries. No downloads."""

from pathlib import Path
import random
import sys
import zlib


def sample():
    rng = random.Random(75)
    compressor = zlib.compressobj(6, wbits=31)
    encoded = bytearray()
    plain = bytearray()
    for packet in range(24):
        lines = [
            f"sector-{packet:02}  {i:05}  sample {rng.randrange(100000):05}\n"
            for i in range(1400 + packet % 4 * 320)
        ]
        chunk = "".join(lines).encode()
        plain.extend(chunk)
        encoded.extend(compressor.compress(chunk))
        encoded.extend(compressor.flush(zlib.Z_BLOCK))
    encoded.extend(compressor.flush())
    return bytes(plain), bytes(encoded)


def main():
    out = Path(sys.argv[1] if len(sys.argv) > 1 else "out/demo")
    out.mkdir(parents=True, exist_ok=True)
    plain, gz = sample()
    (out / "signal.gz").write_bytes(gz)
    rng = random.Random(75)
    with (out / "train.txt").open("w") as trace:
        for i in range(512):
            location = (
                rng.randrange(len(plain))
                if i % 5 == 0
                else rng.randrange(530000, 630000)
            )
            print(location, file=trace)
    print(f"{len(plain):,} decoded bytes in {out}")


if __name__ == "__main__":
    main()
