# GapReserve

**How much of a gzip stream must you decode again if one seek point becomes unreadable?** GapReserve builds a separate binary index for an existing gzip file. Give it a trace of read offsets, a checkpoint budget and a maximum recovery span. It finds an exact minimum for healthy reads under that constraint, can print every non-dominated cost/span pair, and resumes at an earlier block when a record fails its checksum.

![Live terminal capture of the placement frontier, index audit and recovery after a bit flip](docs/tour.png)

## Build and try a real failure

Tested on Ubuntu Linux x86-64 with GNU Make, GCC 11.4 (C++20), zlib 1.2.11 development headers and Python 3.10. The sample generator, tests and benchmark use the Python standard library. On Debian/Ubuntu the packages are build-essential, zlib1g-dev and python3.

```sh
make
make check
python3 examples/tour.py
```

The tour creates a fresh temporary directory, generates telemetry, flips a bit inside a checkpoint window and checks the recovered range against the original. To keep the files, run the commands below from the repository root. Use a new target name each time you build an index.

```sh
python3 examples/demo.py
build/gr scan out/demo/signal.gz
build/gr frontier out/demo/signal.gz out/demo/train.txt 6
build/gr build out/demo/signal.gz out/demo/train.txt out/demo/index.grx 6 auto
build/gr audit out/demo/signal.gz out/demo/index.grx
build/gr read out/demo/signal.gz out/demo/index.grx 540000 4096 > out/range.bin
```

```text
GapReserve  |  196732 B index  |  512 training reads
Mean skip  81089.8 B  |  one-loss span  422840 / 422840 B
GRX1  |  usable 6  |  current max gap 276520 B
One-loss span  422840 B
Decoded starts  276520  393080  562960  742760  975880  1165600
```

The trace is whitespace-separated unsigned decimal byte offsets in decoded space, starting at zero. Repeated offsets represent more requests. Pass an explicit span in bytes instead of `auto` to set a hard ceiling. Auto matches the worst one-loss span of the equal-spacing baseline. The frontier in the screenshot shows that relaxing this to 466,240 B reduces mean training skip to 54,134.3 B for the same six records. The read command writes raw bytes to stdout and diagnostics to stderr.

## Data path

```mermaid
flowchart LR
 G[Gzip] --> S[DEFLATE block scan]
 S --> P[Two-cut dynamic program]
 T[Training offsets] --> P
 P --> F[Cost and span frontier]
 P --> I[GRX1 sidecar]
 I --> V[Check records]
 G --> V
 V --> R[Bit and window restore]
 R --> Q[Requested bytes]
```

**Placement.** Let x include decoded offset 0, the distinct usable block starts and an EOF sentinel. The origin is permanent. For each segment [xᵢ,xⱼ), C(i,j) sums q − xᵢ over its training starts q. Sorted trace prefix sums and boundary ranks give O(1) segment costs. Removing a selected cut j merges its neighboring intervals, so a span limit H is equivalent to checking xₜ − xᵢ ≤ H for every consecutive triple i,j,t. A zero-checkpoint layout must cover the full stream. A nonempty read skips at most H−1 decoded bytes before producing output, excluding the requested bytes.

```text
D₁(0,j) = C(0,j) when xⱼ ≤ H
Dₑ(j,t) = C(j,t) + min { Dₑ₋₁(i,j) | i < j, xᵢ ≥ xₜ − H }
```

Keeping the last two cuts is sufficient because only the new triple and segment change. For fixed j, scan t backwards and update a suffix minimum as eligible i enter. With K internal records and N boundaries, a solve takes O((K+1)N²) time after preprocessing. Two score layers need O(N²) memory and predecessor storage O((K+1)N²). The frontier solves again just below each attained span and collapses equal costs. Every omitted larger span has cost at least that of an already returned feasible layout.

**Storage.** GRX1 has a 28-byte little-endian header with magic, compressed size and CRC32, decoded size, record count, one-loss span and header CRC32. Each fixed 32,784-byte record stores three 32-bit fields (decoded offset, compressed cursor and unused bit count), up to 32 KiB of preceding bytes padded with zeros, and CRC32. The reader restores the high unused bits and window before raw inflation. A failed record CRC triggers a warning and fallback. A second failure, inconsistent header, truncated index or mismatched source fails closed. Publication uses a temporary file and a same-directory hard link to avoid overwriting a competing writer.

## Measurements

```sh
python3 study/experiment.py pilot
python3 study/experiment.py test
```

The [pilot](results/pilot.csv) uses recompressed synthetic telemetry, seeds 0–7. A strict cap had few useful choices on the first two pilot seeds. We tried 15% slack then chose 25% for the relaxed policy and retained the strict comparison. The [held-out experiment](results/test.csv) fetches digest-checked [Vega flights and movies JSON](https://github.com/vega/vega-datasets/tree/main/data) into data and writes new results to out. No source data are redistributed. Python gzip level 6 yielded 27 and 6 internal boundaries respectively. Budgets were 4/7 and 2/4 to fit the streams.

Each of eight seeds (8–15) defines a hot region 6% of the decoded file wide. Training gives it 80% of 800 requests with the remainder uniform. Test uses 160 independent starts per scenario, keeping the region, moving its center by 45% modulo file length, or using entirely uniform demand. All six policies read up to 64 bytes at each identical start. We check their concatenated range CRCs against Python slices. Run `build/gr bench GZ TRAIN TEST K` for your own traces.

**Hypothesis.** A small allowance over equal spacing's one-loss span can recover most of the uncapped placement benefit on stationary workloads. Values below average 100 × (1 − policy mean skip / spaced mean skip) over 32 matched runs per scenario. Negative means more decoding. Last column counts layouts exceeding the relaxed limit among 32 distinct training cases.

| Placement rule | Stable | Moved | Uniform | Over cap |
|---|---:|---:|---:|---:|
| Equal byte spacing, snapped to legal cuts | 0% | 0% | 0% | 0 |
| Training quantiles, snapped | −28.35% | −135.14% | −101.08% | 21 |
| DP without recovery limit | 36.16% | −42.79% | −13.01% | 13 |
| DP at exact spacing limit (auto) | 21.59% | −19.60% | −7.85% | 0 |
| Relaxed DP assuming uniform reads | −7.11% | −4.57% | 0.09% | 0 |
| Relaxed trace DP (125% limit) | 35.80% | −39.10% | −13.70% | 0 |

Relaxed trace placement wins 27/32 stable runs but only 6/32 moved runs. Its average stable p95 skip was 871,868 B versus 848,679 B for spacing. Optimizing mean skip can hurt tail reads. CSV timings are microseconds per in-memory range including inflater startup and output CRC. Policies run in fixed order and host load varies. They exclude planning, file loading and sidecar validation. See the [Vietnamese report](docs/study.docx) for per-stream variability.

## Checks and limits

- `make check` compares 500 random small frontiers to full subset enumeration with each checkpoint removed in turn. Integration tests cover byte equality across boundaries, compression levels, concurrent publication, single and double damage, bad inputs and stale indexes. `make sanitize` rebuilds with ASan and UBSan. Use `make clean` then `make` to return to optimized binaries.
- One nonempty gzip member, no padding, ≤256 MiB each compressed and decoded, ≤600 candidate points (80 for frontier), ≤32 records and ≤1,000,000 offsets per trace. Compressor versions can change block boundaries. Some files cannot fit a requested budget or cap.
- This prototype buffers the compressed source, captures all candidate windows during planning and checks the entire compressed CRC on each CLI open. The guarantee covers decoded skip after one detected record failure with intact source and header. CRC detects accidental corruption and provides no authenticity. Sidecars contain plaintext history and need the same access controls as the data. The publication protocol does not promise power-loss durability.

## Related work

- [zlib zran](https://github.com/madler/zlib/blob/develop/examples/zran.c) documents block restarts with saved bits and history. [indexed_gzip](https://github.com/pauldmccarthy/indexed_gzip) offers seekable Python files. GapReserve implements the placement optimizer and binary reader in C++ using [zlib](https://zlib.net/) for DEFLATE and CRC.
- [MoonGzIndex](https://github.com/Rz-coder8848/MoonGzIndex/blob/main/docs/design.md) describes budget thinning and explicit intervals. [iluvatar](https://github.com/tibordp/iluvatar/blob/main/src/engine/checkpoint_strategy.rs) provides configurable online placement strategies. Here an offline trace, hard one-record-loss bound and full cost/span frontier drive layout selection. The benchmark compares policies within this decoder. No cross-library speed claim is intended.

MIT license for the project. External corpora and libraries retain their own terms.
