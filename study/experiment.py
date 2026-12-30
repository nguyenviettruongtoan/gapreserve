"""Matched policies over identical synthetic queries on public byte streams."""

import argparse
import csv
import gzip
import hashlib
import io
from pathlib import Path
import random
import statistics
import subprocess
import tempfile
from urllib.request import urlopen
import zlib

DATA = {
    "flights-200k.json": "82c60682ccdec1a9cf1102b2a011bef789243053f1ac01a531580c72be3d8bc0",
    "movies.json": "e63c499759e3b07b49563e036f55290f87feb56def8703ec049ca305ab1523d3",
}


def dataset(name):
    path = Path("data") / name
    path.parent.mkdir(exist_ok=True)
    if path.exists():
        raw = path.read_bytes()
    else:
        url = "https://raw.githubusercontent.com/vega/vega-datasets/main/data/" + name
        with urlopen(url, timeout=60) as stream:
            raw = stream.read(15_000_000)
    if hashlib.sha256(raw).hexdigest() != DATA[name]:
        raise ValueError(f"unexpected data in {name}")
    if not path.exists():
        path.write_bytes(raw)
    return raw


def requests(n, seed, center, count):
    rng = random.Random(seed)
    result = []
    for _ in range(count):
        if center is None or rng.random() < 0.2:
            result.append(rng.randrange(n))
        else:
            result.append(int(n * (center + rng.uniform(-0.03, 0.03))))
    return result


def one(root, source, raw, k, seed, scenario):
    hot = 0.14 + 0.09 * (seed % 8)
    train = requests(len(raw), seed, hot, 800)
    center = {"stable": hot, "shift": (hot + 0.45) % 1, "uniform": None}[scenario]
    queries = requests(len(raw), 10000 + seed, center, 160)
    for name, seq in [("train", train), ("test", queries)]:
        (root / name).write_text("".join(f"{q}\n" for q in seq))
    digest = zlib.crc32(b"".join(raw[q : q + 64] for q in queries))
    out = subprocess.check_output(
        ["build/gr", "bench", source, root / "train", root / "test", str(k)], text=True
    )
    rows = list(csv.DictReader(io.StringIO(out)))
    if len(rows) != 6 or any(int(r["crc"]) != digest for r in rows):
        raise RuntimeError("read verification failed")
    spaced = rows[0]
    reserve = rows[-1]
    if int(reserve["span"]) > int(spaced["span"]) * 125 // 100 or int(
        reserve["train_total"]
    ) > int(spaced["train_total"]):
        raise RuntimeError("domination check failed")
    return rows


def runs(root, pilot):
    if pilot:
        import sys

        sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
        from examples.demo import sample

        inputs = [("demo", sample()[0])]
    else:
        inputs = [(name, dataset(name)) for name in DATA]
    for name, raw in inputs:
        source = root / "stream.gz"
        source.write_bytes(gzip.compress(raw, compresslevel=6, mtime=0))
        print(
            name,
            subprocess.check_output(["build/gr", "scan", source], text=True).strip(),
            flush=True,
        )
        budgets = {"demo": [4], "movies.json": [2, 4], "flights-200k.json": [4, 7]}
        for k in budgets[name]:
            for seed in range(8) if pilot else range(8, 16):
                for scenario in ("stable", "shift", "uniform"):
                    for row in one(root, source, raw, k, seed, scenario):
                        yield dict(
                            dataset=name, k=k, seed=seed, scenario=scenario, **row
                        )


def summarize(rows):
    for scenario in ("stable", "shift", "uniform"):
        print(scenario, "/ means over runs")
        for policy in dict.fromkeys(r["policy"] for r in rows):
            group = [
                r for r in rows if r["scenario"] == scenario and r["policy"] == policy
            ]
            print(
                policy,
                *[
                    round(statistics.mean(float(r[key]) for r in group), 2)
                    for key in ("mean", "p95", "span", "us")
                ],
            )
    for name, k in dict.fromkeys((r["dataset"], r["k"]) for r in rows):
        print(name, k, "/ paired reduction vs spaced (%)")
        for scenario in ("stable", "shift", "uniform"):
            group = [
                r
                for r in rows
                if (r["dataset"], r["k"], r["scenario"]) == (name, k, scenario)
            ]
            pairs = {}
            for r in group:
                pairs.setdefault(r["seed"], {})[r["policy"]] = float(r["mean"])
            gains = [100 * (1 - p["reserve"] / p["spaced"]) for p in pairs.values()]
            print(
                scenario,
                round(statistics.mean(gains), 2),
                round(statistics.stdev(gains), 2),
                sum(g > 0 for g in gains),
            )


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("split", choices=["pilot", "test"])
    parser.add_argument("--out", type=Path, default=Path("out"))
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        rows = list(runs(Path(tmp), args.split == "pilot"))
    args.out.mkdir(exist_ok=True, parents=True)
    with (args.out / (args.split + ".csv")).open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=list(rows[0]), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)
    summarize(rows)
