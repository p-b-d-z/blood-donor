# Benchmarks and chosen defaults

All numbers were measured on this workstation with Blood 0.0.26 (native LLVM, `-O3` for the
micro-suite), a 13th Gen Intel Core i7-13700H (20 threads), Linux 7.0, using the Blood Mono/CLI
build from this repository. Raw outputs are kept in `benchmarks-micro.txt` and
`benchmarks-e2e.txt`.

No performance choice in Donor is based on a guess: every option below was measured.

## 1. Micro-benchmarks (`blood bench`, 4 MiB home-like mix, single thread)

| Benchmark | Median | Throughput |
|---|---:|---:|
| FastCDC chunking, 256K/1M/4M | 1.65 ms / 4 MiB | **2.54 GB/s** |
| FastCDC chunking, 64K/256K/1M | 1.80 ms / 4 MiB | 2.34 GB/s |
| Fixed chunking 1M | 2.5 ns / chunk | (no hashing) |
| BLAKE3 (1 MiB chunk) | 271 µs | **3.87 GB/s** |
| xxHash64 (1 MiB chunk, benchmark-only alternative) | 59 µs | 17.7 GB/s |
| zstd payload encode (1 MiB) | 2.16 ms | 485 MB/s |
| zstd chunk encode + frame (1 MiB) | 2.73 ms | 384 MB/s |
| zstd chunk decode + verify (1 MiB) | 0.98 ms | 1.07 GB/s |
| Whole pipeline: FastCDC + BLAKE3 + zstd | 8.10 ms / 4 MiB | **518 MB/s** |
| Whole pipeline: Fixed 1M + BLAKE3 + zstd | 9.76 ms / 4 MiB | 430 MB/s |
| Whole pipeline: FastCDC + BLAKE3, no compression | 3.21 ms / 4 MiB | 1.31 GB/s |

What this shows:

- Content-defined chunking is cheap (2.5 GB/s), so FastCDC costs little next to compression.
- BLAKE3 is fast enough for content ids (3.9 GB/s); xxHash64 is 4.5× faster but not collision
  resistant, so it is kept only as a benchmarked alternative, never as an id.
- zstd encoding is the CPU bottleneck (~380–490 MB/s single thread); decoding is ~1 GB/s.
- With zstd, whole-pipeline throughput is **~430–520 MB/s** on one core. This is why the default
  is FastCDC + BLAKE3 + zstd, and why compression is the knob to turn off when CPU-bound.

## 2. End-to-end on real files and a directory store (`donor-cli bench`)

32 MiB synthetic corpus: four 4 MiB text documents, four 4 MiB incompressible blobs, 48 small
small files. Each variant used a fresh state directory and fresh bucket. "Shift" inserts two
lines at the start of one 4 MiB text document and runs an incremental backup: it measures how
much is re-uploaded when content moves.

| Variant | Cold full | MB/s | Stored | Ratio | Chunks | Warm (no change) | Shift re-upload |
|---|---:|---:|---:|---:|---:|---:|---:|
| fixed 256K · zstd | 81.3 ms | 416 | 19.9 MB | 61.5% | 176 | 0.5 ms | 968 KB |
| fixed 1M · zstd | 70.3 ms | 481 | 19.9 MB | 61.6% | 80 | 0.4 ms | 975 KB |
| fixed 4M · zstd | 69.0 ms | 490 | 19.9 MB | 61.6% | 56 | 0.4 ms | 977 KB |
| cdc 64K/256K/1M · zstd | 86.2 ms | 393 | 19.9 MB | 61.5% | 159 | 0.5 ms | **28.4 KB** |
| **cdc 256K/1M/4M · zstd (default)** | **80.4 ms** | **421** | **19.9 MB** | **61.6%** | **83** | **0.4 ms** | **312 KB** |
| cdc 256K/1M/4M · none | 36.3 ms | 931 | 32.3 MB | 100% | 83 | 0.5 ms | 1.3 MB |
| fixed 1M · none | 25.6 ms | 1321 | 32.3 MB | 100% | 80 | 0.5 ms | 4.0 MB |

Restore of the default variant: **30.6 ms for 32 MiB (1.1 GB/s)**, 56 files, 83 chunks.

What this shows:

- Warm incremental backups are effectively free (0.4–0.5 ms): unchanged files are served from
  the size+mtime scan cache without reading or hashing them.
- zstd stores 38% less data for this mix and costs ~2× CPU time; worthwhile for any remote
  Remote Data store, so it is the default.
- On shifted edits, fixed chunking re-uploads the whole affected chunk (~970 KB), while FastCDC
  re-uploads only the chunks whose boundaries actually moved. `cdc 256K/1M/4M` re-uploads
  **3× less** than fixed 4M and keeps 2× fewer chunks than `cdc 64K/256K/1M` (fewer PUTs on S3,
  where request latency dominates).
- Disabling zstd is 2.2× faster cold (931 MB/s) and is the right choice for incompressible data
  (media, archives) or a local-folder Remote Data store.

### Chosen defaults

`donor.model.BackupOptions` defaults to **FastCDC min 256 KiB / avg 1 MiB / max 4 MiB, BLAKE3
ids, zstd**. It is within 16% of the fastest cold variant, stores the same bytes as every
other zstd variant, has the best dedupe-per-chunk-count trade-off, and its restore reaches
1.1 GB/s. Every option remains configurable in `config.json` (`backup` section) and can be
re-benchmarked with `donor-cli bench [CORPUS_DIR]`.

## 3. Not benchmarked yet (known work)

- Parallel chunk compression (zstd is single-threaded per call here; the machine has 20 threads,
  so a worker pool should be able to push the pipeline above 1 GB/s).
- Network throughput on real buckets (the mock server measures request correctness, not speed);
  S3 flushes now send up to 16 signed PUTs concurrently via `http.Client.execute_all`.
