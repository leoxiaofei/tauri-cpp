# Rust baseline benchmark (`bench/rust_baseline`)

A standalone Rust binary that establishes the baseline for the tauri-cpp
JSON / IPC hot path. It implements the same workload as the C++ counterpart, `bench/bench_ipc.cpp`
(the C++ benchmark builds on all three platforms; this baseline needs cargo).

The purpose is a fair comparison, not an absolute number: build this and the C++
benchmark on the same machine, run them in the same session, with the same
payloads, iteration counts and warmup, then compare `ns_per_op`.

Only `serde_json` and `std` are used. The program is a single binary and never
touches files outside this directory except for writing `results.json`.

## Requirements

- Rust stable **1.66 or newer** (`std::hint::black_box`; developed and measured
  with `rustc 1.100.0`).
- Network access on the first build, to fetch `serde_json` 1.x from crates.io.
  `Cargo.lock` pins the resolved versions (currently `serde_json 1.0.157`).
- Windows for the `cpu` / `os` metadata fields, which are collected with
  PowerShell (`Get-CimInstance ...`) after the timed loops. The benchmarks are
  portable; if PowerShell is unavailable these fields fall back to `unknown` /
  std's OS and architecture constants.

## Run

```powershell
cd bench/rust_baseline
cargo run --release
```

Always use `--release`. A debug build is roughly an order of magnitude slower
and is not comparable to a C++ release build.

To build strictly from the checked-in lockfile:

```powershell
cargo run --release --locked
```

Each of the three workloads first runs a **50,000-iteration warmup** and then the
timed run. Timing uses `std::time::Instant` around the measured loop only.
`ns_per_op = total_ns / iterations`, rounded to three decimals. Metadata
collection (`rustc -V`, WMI/PowerShell) happens after the measurements so it
cannot perturb them.

## Output

stdout, stable machine-readable format:

```text
json_decode iterations=1000000 total_ns=<n> ns_per_op=<f>
json_encode iterations=1000000 total_ns=<n> ns_per_op=<f>
command_dispatch iterations=500000 total_ns=<n> ns_per_op=<f>
BEGIN_RESULTS_JSON
{ ... pretty-printed results object ... }
END_RESULTS_JSON
```

The JSON between the markers is also written to
`bench/rust_baseline/results.json` (same content, plus a trailing newline). The
path is resolved from `CARGO_MANIFEST_DIR`, so the file lands next to
`Cargo.toml` even if you run the binary from another directory.

Top-level JSON fields:

| field | meaning |
| --- | --- |
| `toolchain` | output of `rustc -V` |
| `cpu` | `Get-CimInstance Win32_Processor \| Select-Object -ExpandProperty Name` |
| `os` | Windows caption + version + Rust target architecture |
| `timestamp_utc` | ISO-8601 UTC time the report was produced |
| `warmup_iterations` | always `50000` |
| `json_decode`, `json_encode`, `command_dispatch` | per-benchmark objects |

Each per-benchmark object contains `iterations`, `total_ns`, `ns_per_op`, and
`checksum` (the anti-optimization sink described below; it is not a timing
result).

## Workload (parity contract)

Request payload `P`, exactly these bytes and no whitespace:

```json
{"name":"Tauri","count":42,"ratio":0.75,"tags":["a","b","c"],"nested":{"x":1,"y":2},"active":true}
```

| benchmark | warmup | iterations | per-iteration work |
| --- | ---: | ---: | --- |
| `json_decode` | 50,000 | 1,000,000 | `serde_json::from_str::<Value>(P)`; read `name.len()`, `count as u64`, `ratio as f64`, `tags.len()`, `nested.x as u64`, `active as bool`; accumulate all six |
| `json_encode` | 50,000 | 1,000,000 | build `{"message":"Hello, Tauri!","count":42,"ok":true,"values":[1,2,3,4,5]}` fresh with `json!`; `to_string` it; accumulate string length |
| `command_dispatch` | 50,000 | 500,000 | parse `P`; clone `name` (String), `count` (u64), `ratio` (f64), `active` (bool) by key; `format!("Hello, {}! x{}", name, count)`; build `{"ok":true,"result":{"message","ratio","active"}}` with `json!`; serialize; accumulate string length |

For `json_decode`, the checksum adds `name.len()` (5), `count` (42),
`ratio.to_bits()`, `tags.len()` (3), `nested.x` (1) and `active` (1) per
iteration, using wrapping `u64` arithmetic. Accumulating the f64 by its IEEE-754
bit pattern keeps the checksum exact; the C++ mirror can do the same in C++17
with `std::memcpy` into a `uint64_t`.

The per-iteration accumulator is fed to `std::hint::black_box`, and its final
value is reported in `results.json`, so the optimizer cannot delete the work.

### Checksums to verify against the C++ mirror

With the iteration counts above (and wrapping `u64` arithmetic), the expected
checksums are:

| benchmark | checksum |
| --- | ---: |
| `json_decode` | `14555633995713443072` |
| `json_encode` | `69000000` (69 bytes × 1,000,000) |
| `command_dispatch` | `39500000` (79 bytes × 500,000) |

The two length-based checksums do not depend on JSON object key order, only on
the serialized byte length. The C++ writer must therefore use compact number
formatting (`0.75`, not `0.750000`) and no whitespace, exactly like
`serde_json::to_string`.

## C++ counterpart

`bench/bench_ipc.cpp` is the intended C++ counterpart and **is not written
yet**. Mirror the following when it is added:

- same payload `P`, same response shapes and iteration/warmup counts;
- wall-clock timing (`std::chrono::steady_clock`) around the measured loop only;
- the same `u64` accumulator semantics (`checksum` values above are the target);
- compact serialization and the same three `name iterations=... total_ns=...
  ns_per_op=...` stdout lines;
- release optimization (`CMAKE_BUILD_TYPE=Release`) on the same machine and in
  the same session.

The top-level CMake option already exists
(`-DTAURI_BUILD_BENCHMARKS=ON`), but `bench/CMakeLists.txt` does not exist yet
either; this directory only contains the Rust baseline.

## Measurement notes

- One single-threaded process, benchmarks run sequentially in this order:
  `json_decode`, `json_encode`, `command_dispatch`.
- No CPU affinity pinning or frequency locking is done; short warmups mean the
  first benchmark can see a slightly different CPU boost state. Treat
  differences below ~5% as noise and compare `ns_per_op` across a few runs
  (each run overwrites `results.json`).
- Close other CPU-heavy applications before a comparison run.
- `total_ns` should only be compared between identical iteration counts; use
  `ns_per_op` for the Rust-vs-C++ comparison.

## Reference run

Development machine, 2026-12-07:
Intel(R) Core(TM) Ultra 7 265K, Microsoft Windows 11 Pro 10.0.28000 (x86_64),
rustc 1.100.0, serde_json 1.0.157, `cargo run --release`.

| benchmark | `total_ns` | `ns_per_op` |
| --- | ---: | ---: |
| `json_decode` | 700,419,700 | 700.420 |
| `json_encode` | 304,353,200 | 304.353 |
| `command_dispatch` | 540,139,200 | 1080.278 |

Across four consecutive runs on this machine the spread was roughly 700–719
ns/op for `json_decode`, 300–304 ns/op for `json_encode`, and 1059–1094 ns/op
for `command_dispatch`. These numbers are indicative only; rerun on the actual
comparison machine.

