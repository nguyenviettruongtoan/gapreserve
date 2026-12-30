"""Run the complete demo in a fresh temporary directory."""

from pathlib import Path
import subprocess
import tempfile
import sys
from demo import sample


def run(*args):
    return subprocess.check_output(["build/gr", *map(str, args)])


def title(label):
    if sys.stdout.isatty():
        label = "\033[1;36m" + label + "\033[0m"
    print("\n" + label, flush=True)


def tour(root):
    source = root / "signal.gz"
    train = root / "train.txt"
    good = root / "ok.grx"
    bad = root / "damaged.grx"
    title("GAPRESERVE    /    Single-member gzip    /    Six checkpoints")
    subprocess.run(
        [sys.executable, "examples/demo.py", root],
        check=True,
        stdout=subprocess.DEVNULL,
    )
    print(run("scan", source).decode(), end="")
    title("Trade-off    /    Each row is a non-dominated placement")
    print(run("frontier", source, train, 6).decode(), end="")
    title("Index    /    Match the recovery span of equal spacing")
    print(run("build", source, train, good, 6, "auto").decode(), end="")
    print(run("audit", source, good).decode(), end="")
    title("Recovery    /    Flip a bit inside the third checkpoint")
    data = bytearray(good.read_bytes())
    position = 28 + 2 * 32784
    start = int.from_bytes(data[position : position + 4], "little")
    data[position + 40] ^= 1
    bad.write_bytes(data)
    raw = sample()[0]
    block = run("read", source, bad, start, 4096)
    if block != raw[start : start + 4096]:
        raise RuntimeError("read mismatch")
    print(f"Verified {len(block):,} bytes from offset {start:,} against raw telemetry.")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        tour(Path(tmp))
