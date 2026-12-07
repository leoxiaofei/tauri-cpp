//! Rust baseline benchmark for tauri-cpp.
//!
//! This binary measures the same three operations that the C++ implementation
//! will measure in `bench/bench_ipc.cpp` (not written yet):
//!
//!   A) `json_decode`       parse the fixed request payload into a DOM and read
//!                          one scalar/array from each field.
//!   B) `json_encode`       build the fixed response DOM from scratch and
//!                          serialize it to a compact string.
//!   C) `command_dispatch`  parse the request payload, deserialize the `greet`
//!                          command arguments by key, format the greeting,
//!                          build the response DOM, and serialize it.
//!
//! Every benchmark uses the same payload/response as the C++ counterpart and a
//! 50,000-iteration warmup before a timed run. The measured work is exactly the
//! code in `run_*` below; metadata collection (PowerShell, rustc) happens after
//! the timed loops so it cannot perturb them.
//!
//! Only `serde_json` is used in addition to `std`. `std::hint::black_box`
//! (stable since Rust 1.66) consumes the per-iteration checksums so LLVM cannot
//! delete the work, and the checksums are part of the printed JSON.
//!
//! Output format (stdout, stable):
//!
//!   json_decode iterations=<n> total_ns=<n> ns_per_op=<f>
//!   json_encode iterations=<n> total_ns=<n> ns_per_op=<f>
//!   command_dispatch iterations=<n> total_ns=<n> ns_per_op=<f>
//!   BEGIN_RESULTS_JSON
//!   { ...pretty-printed results object, identical to results.json... }
//!   END_RESULTS_JSON
//!
//! The results object is also written to `bench/rust_baseline/results.json`.

use std::hint::black_box;
use std::process::Command;
use std::time::{Instant, SystemTime, UNIX_EPOCH};

use serde_json::{json, Value};

/// The exact request payload shared with the C++ benchmark. Compact JSON, no
/// whitespace, one fixed byte string.
const PAYLOAD: &str = r#"{"name":"Tauri","count":42,"ratio":0.75,"tags":["a","b","c"],"nested":{"x":1,"y":2},"active":true}"#;

const WARMUP_ITERATIONS: u64 = 50_000;
const JSON_DECODE_ITERATIONS: u64 = 1_000_000;
const JSON_ENCODE_ITERATIONS: u64 = 1_000_000;
const COMMAND_DISPATCH_ITERATIONS: u64 = 500_000;

#[derive(Clone, Copy)]
struct BenchResult {
    iterations: u64,
    total_ns: u64,
    ns_per_op: f64,
    /// Accumulated per-iteration checksum. It proves the loop actually ran and
    /// keeps the work observable; it is not a timing result.
    checksum: u64,
}

/// A) Parse the request payload and read every field serde_json-style.
fn run_json_decode(iterations: u64) -> u64 {
    let mut checksum: u64 = 0;

    for _ in 0..iterations {
        let value: Value = serde_json::from_str(black_box(PAYLOAD)).unwrap();

        let name_len = value["name"].as_str().unwrap().len() as u64;
        let count = value["count"].as_u64().unwrap();
        let ratio = value["ratio"].as_f64().unwrap();
        let tags_len = value["tags"].as_array().unwrap().len() as u64;
        let nested_x = value["nested"]["x"].as_u64().unwrap();
        let active = value["active"].as_bool().unwrap();

        // Accumulate every field that was read. The f64 is accumulated via its
        // IEEE-754 bit pattern so the checksum is exact and reproducible in C++
        // (there `memcpy` the double into a `uint64_t`).
        checksum = checksum
            .wrapping_add(name_len)
            .wrapping_add(count)
            .wrapping_add(ratio.to_bits())
            .wrapping_add(tags_len)
            .wrapping_add(nested_x)
            .wrapping_add(active as u64);

        black_box(&value);
    }

    checksum
}

/// B) Build the response DOM from scratch and serialize it.
fn run_json_encode(iterations: u64) -> u64 {
    let mut checksum: u64 = 0;

    for _ in 0..iterations {
        // Built fresh each iteration, like a C++ DOM writer would do.
        let response = json!({
            "message": "Hello, Tauri!",
            "count": 42,
            "ok": true,
            "values": [1, 2, 3, 4, 5],
        });

        let encoded = serde_json::to_string(black_box(&response)).unwrap();
        checksum = checksum.wrapping_add(encoded.len() as u64);

        black_box(&encoded);
    }

    checksum
}

/// C) Tauri-style `greet` command dispatch: parse payload, deserialize
/// arguments by key lookup, run the command, build and serialize the response.
fn run_command_dispatch(iterations: u64) -> u64 {
    let mut checksum: u64 = 0;

    for _ in 0..iterations {
        let payload: Value = serde_json::from_str(black_box(PAYLOAD)).unwrap();

        // What a Tauri-generated argument deserializer does for
        // `greet(name: String, count: u64, ratio: f64, active: bool)`.
        let name: String = payload["name"].as_str().unwrap().to_owned();
        let count: u64 = payload["count"].as_u64().unwrap();
        let ratio: f64 = payload["ratio"].as_f64().unwrap();
        let active: bool = payload["active"].as_bool().unwrap();

        let message = format!("Hello, {}! x{}", name, count);

        let response = json!({
            "ok": true,
            "result": {
                "message": message,
                "ratio": ratio,
                "active": active,
            },
        });

        let encoded = serde_json::to_string(black_box(&response)).unwrap();
        checksum = checksum.wrapping_add(encoded.len() as u64);

        black_box(&encoded);
    }

    checksum
}

/// Runs one 50k-iteration warmup and then the timed loop, prints the stable
/// result line, and returns the numbers for the JSON report.
fn measure(name: &str, iterations: u64, workload: fn(u64) -> u64) -> BenchResult {
    // Warmup: identical code path, same payload, fixed 50,000 iterations.
    black_box(workload(black_box(WARMUP_ITERATIONS)));

    let started = Instant::now();
    let checksum = workload(black_box(iterations));
    let total_ns = u64::try_from(started.elapsed().as_nanos()).unwrap_or(u64::MAX);
    black_box(checksum);

    let ns_per_op = round3(total_ns as f64 / iterations as f64);

    println!("{name} iterations={iterations} total_ns={total_ns} ns_per_op={ns_per_op:.3}");

    BenchResult {
        iterations,
        total_ns,
        ns_per_op,
        checksum,
    }
}

fn round3(value: f64) -> f64 {
    (value * 1000.0).round() / 1000.0
}

fn bench_to_json(result: BenchResult) -> Value {
    json!({
        "iterations": result.iterations,
        "total_ns": result.total_ns,
        "ns_per_op": result.ns_per_op,
        "checksum": result.checksum,
    })
}

/// Fail fast if the payload or one of the expected result shapes is wrong;
/// otherwise a typo would silently benchmark something else.
fn verify_workload() {
    assert!(
        !PAYLOAD.chars().any(char::is_whitespace),
        "PAYLOAD must be compact JSON with no whitespace"
    );

    let value: Value = serde_json::from_str(PAYLOAD).expect("PAYLOAD must be valid JSON");
    assert_eq!(value["name"].as_str(), Some("Tauri"));
    assert_eq!(value["count"].as_u64(), Some(42));
    assert_eq!(value["ratio"].as_f64(), Some(0.75));
    assert_eq!(value["tags"].as_array().map(Vec::len), Some(3));
    assert_eq!(value["nested"]["x"].as_u64(), Some(1));
    assert_eq!(value["active"].as_bool(), Some(true));

    let encoded_encode = serde_json::to_string(&json!({
        "message": "Hello, Tauri!",
        "count": 42,
        "ok": true,
        "values": [1, 2, 3, 4, 5],
    }))
    .expect("encode response must serialize");
    let encode_value: Value =
        serde_json::from_str(&encoded_encode).expect("encoded response must parse");
    assert_eq!(encode_value["message"].as_str(), Some("Hello, Tauri!"));
    assert_eq!(encode_value["count"].as_u64(), Some(42));
    assert_eq!(encode_value["ok"].as_bool(), Some(true));
    assert_eq!(
        encode_value["values"],
        json!([1, 2, 3, 4, 5]),
        "values array must round-trip"
    );

    let message = format!("Hello, {}! x{}", "Tauri", 42);
    assert_eq!(message, "Hello, Tauri! x42");
    let encoded_dispatch = serde_json::to_string(&json!({
        "ok": true,
        "result": {
            "message": message,
            "ratio": 0.75,
            "active": true,
        },
    }))
    .expect("dispatch response must serialize");
    let dispatch_value: Value =
        serde_json::from_str(&encoded_dispatch).expect("encoded dispatch response must parse");
    assert_eq!(dispatch_value["ok"].as_bool(), Some(true));
    assert_eq!(
        dispatch_value["result"]["message"].as_str(),
        Some("Hello, Tauri! x42")
    );
    assert_eq!(dispatch_value["result"]["ratio"].as_f64(), Some(0.75));
    assert_eq!(dispatch_value["result"]["active"].as_bool(), Some(true));
}

/// Run a command and return its trimmed stdout, or `None` if it failed or
/// produced nothing. Used only for report metadata.
fn run_command(program: &str, args: &[&str]) -> Option<String> {
    let output = Command::new(program).args(args).output().ok()?;
    if !output.status.success() {
        return None;
    }
    let text = String::from_utf8_lossy(&output.stdout).trim().to_string();
    if text.is_empty() {
        None
    } else {
        Some(text)
    }
}

/// `rustc -V`, e.g. `rustc 1.100.0 (0ef1bc386 2026-11-09)`.
fn detect_toolchain() -> String {
    run_command("rustc", &["-V"]).unwrap_or_else(|| "unknown".to_string())
}

/// CPU name from the same PowerShell command documented in the README.
fn detect_cpu() -> String {
    run_command(
        "powershell.exe",
        &[
            "-NoProfile",
            "-NonInteractive",
            "-Command",
            "Get-CimInstance Win32_Processor | Select-Object -ExpandProperty Name",
        ],
    )
    .map(|text| {
        text.lines()
            .map(str::trim)
            .filter(|line| !line.is_empty())
            .collect::<Vec<_>>()
            .join("; ")
    })
    .unwrap_or_else(|| "unknown".to_string())
}

/// OS caption/version, with the Rust target architecture appended. Falls back
/// to std's OS/architecture constants when PowerShell is unavailable.
fn detect_os() -> String {
    let arch = std::env::consts::ARCH;
    let description = run_command(
        "powershell.exe",
        &[
            "-NoProfile",
            "-NonInteractive",
            "-Command",
            "$os = Get-CimInstance Win32_OperatingSystem; Write-Output ($os.Caption + ' ' + $os.Version)",
        ],
    );

    match description {
        Some(text) => {
            let line = text.lines().next().unwrap_or("").trim();
            if line.is_empty() {
                format!("{} ({arch})", std::env::consts::OS)
            } else {
                format!("{line} ({arch})")
            }
        }
        None => format!("{} ({arch})", std::env::consts::OS),
    }
}

/// UTC ISO-8601 timestamp with millisecond precision, e.g.
/// `2026-12-07T13:34:57.123Z`. Implemented with std only (no chrono).
fn format_utc_now() -> String {
    let now = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default();

    let total_seconds = now.as_secs() as i64;
    let days_since_epoch = total_seconds.div_euclid(86_400);
    let seconds_of_day = total_seconds.rem_euclid(86_400);
    let (year, month, day) = civil_from_days(days_since_epoch);

    let hour = seconds_of_day / 3_600;
    let minute = (seconds_of_day % 3_600) / 60;
    let second = seconds_of_day % 60;

    format!(
        "{year:04}-{month:02}-{day:02}T{hour:02}:{minute:02}:{second:02}.{:03}Z",
        now.subsec_millis()
    )
}

/// Howard Hinnant's `civil_from_days`: convert days since 1970-01-01 UTC to a
/// proleptic Gregorian (year, month, day).
fn civil_from_days(days_since_epoch: i64) -> (i64, i64, i64) {
    let z = days_since_epoch + 719_468;
    let era = if z >= 0 { z } else { z - 146_096 } / 146_097;
    let doe = z - era * 146_097; // [0, 146096]
    let yoe = (doe - doe / 1_460 + doe / 36_524 - doe / 146_096) / 365; // [0, 399]
    let year = yoe + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100); // [0, 365]
    let mp = (5 * doy + 2) / 153; // [0, 11]
    let day = doy - (153 * mp + 2) / 5 + 1; // [1, 31]
    let month = if mp < 10 { mp + 3 } else { mp - 9 }; // [1, 12]
    (if month <= 2 { year + 1 } else { year }, month, day)
}

fn main() {
    verify_workload();

    eprintln!("rust_baseline: warmup = {WARMUP_ITERATIONS} iterations per benchmark");
    eprintln!("rust_baseline: measuring (release build expected) ...");

    let decode = measure("json_decode", JSON_DECODE_ITERATIONS, run_json_decode);
    let encode = measure("json_encode", JSON_ENCODE_ITERATIONS, run_json_encode);
    let dispatch = measure(
        "command_dispatch",
        COMMAND_DISPATCH_ITERATIONS,
        run_command_dispatch,
    );

    // Metadata is collected after the timed sections so process starts and
    // PowerShell/WMI queries cannot influence the measurements.
    let toolchain = detect_toolchain();
    let cpu = detect_cpu();
    let os = detect_os();

    let results = json!({
        "toolchain": toolchain,
        "cpu": cpu,
        "os": os,
        "timestamp_utc": format_utc_now(),
        "warmup_iterations": WARMUP_ITERATIONS,
        "json_decode": bench_to_json(decode),
        "json_encode": bench_to_json(encode),
        "command_dispatch": bench_to_json(dispatch),
    });

    let results_text =
        serde_json::to_string_pretty(&results).expect("results object must serialize to JSON");

    println!("BEGIN_RESULTS_JSON");
    println!("{results_text}");
    println!("END_RESULTS_JSON");

    let results_path = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("results.json");
    if let Err(error) = std::fs::write(&results_path, format!("{results_text}\n")) {
        panic!("failed to write {}: {error}", results_path.display());
    }
    eprintln!("rust_baseline: wrote {}", results_path.display());
}
